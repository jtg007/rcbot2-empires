// TODO 3.10b step 3 / Etappe P1-b: an engineer answers vehicle & human infantry "I need ammo"
// calls (emp_menu_command 29 / 14 & team chat) and proactively drops supply crates for nearby
// low-ammo teammates on foot under strict combat/cover/dedup guards (bot_empires_ammo_resupply.h).
// He walks up, selects build item 7 (`engSelect 7` writes m_iEngineerBuildItem +0x128c,
// Command_engSelect 0x64e0e0) with the kit active and fires once: PrimaryAttack -> BuildAmmoCrate
// 0x3ce830 puts an emp_eng_crate at the build location at once (no construction). Cooldown:
// m_flEngineerNextSupply (60..200 s).
#include "bot_empires.h"
#include "bot_empires_internal.h"
#include "bot_empires_ammo_resupply.h"
#include "bot_empires_native_placement.h"
#include "bot_buttons.h"
#include "bot_empires_world_snapshot.h"
#include "bot_globals.h"
#include "bot_getprop.h"
#include "bot_navmesh_api.h"
#include "bot_schedule.h"
#include "bot_cvars.h"
#include "in_buttons.h"
#include "iplayerinfo.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

int EmpiresVehiclePlayerVehicle(const CBotEmpires* bot, const edict_t* player);
bool EmpiresEngibotWithinLeash(const edict_t* player, const Vector& at); // bot_empires_engibot.cpp

namespace
{
// Trace filter that skips one entity (the engineer itself, for the miss diagnosis).
class CTraceFilterSimpleLocal : public CTraceFilter
{
public:
	explicit CTraceFilterSimpleLocal(const IHandleEntity* skip) : m_skip(skip) {}
	bool ShouldHitEntity(IHandleEntity* entity, int) override { return entity != m_skip; }
private:
	const IHandleEntity* m_skip;
};

constexpr float kPlaceRange = 450.0f; // from a vehicle's origin; the crate reaches 1000
constexpr int kMaxTries = 4;

// Per-team central receiver/spot claim & cooldown table preventing duplicate crates when
// multiple friendly engineers pass nearby low-ammo teammates simultaneously.
EmpiresAmmoResupply::ReceiverClaimTable s_proactiveClaims[4];

int ClampTeamSlot(int team)
{
	return (team >= 0 && team <= 3) ? team : 0;
}

bool IsCrate(edict_t* e)
{
	return e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
		std::strcmp(e->GetClassName(), "emp_eng_crate") == 0;
}

// Seated commanders detach m_hVehicle (-1), report IsInAVehicle()==false and move their player
// entity to (0, 0, 0). Never target them with infantry ammo walks or proactive drops.
bool PlayerInCommanderMode(edict_t* player)
{
	if (engine == nullptr || player == nullptr || player->IsFree())
		return false;
	bool commander = false;
	EmpiresNativePlacement::ContextIdentity identity;
	if (EmpiresNativePlacement::CaptureContext(engine->IndexOfEdict(player), identity) &&
		EmpiresNativePlacement::ReadCommanderMode(identity, commander) && commander)
		return true;
	const Vector o = CBotGlobals::entityOrigin(player);
	return o.x == 0.0f && o.y == 0.0f && o.z == 0.0f;
}

int CratesNear(const Vector& at, float radius)
{
	int n = 0;
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		for (const EmpiresSnapshotPoint& c : GetEmpiresWorldSnapshot().crates)
			if (Dist2D(c.origin, at) < radius)
				++n;
		return n;
	}
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (IsCrate(e) && Dist2D(CBotGlobals::entityOrigin(e), at) < radius)
			++n;
	}
	return n;
}

// Own-team crates on our level near `at`, as index + serial (a freed slot may be reused).
constexpr float kCrateRadius = 300.0f;
constexpr float kCrateHeight = 100.0f;

bool IsOwnCrateNear(edict_t* e, int team, const Vector& at)
{
	if (!IsCrate(e) || CClassInterface::getTeam(e) != team)
		return false;
	const Vector c = CBotGlobals::entityOrigin(e);
	return Dist2D(c, at) < kCrateRadius && std::fabs(c.z - at.z) < kCrateHeight;
}

int CrateKey(int index, const edict_t* e)
{
	return index + e->m_NetworkSerialNumber * 4096;
}

void OwnCratesNear(int team, const Vector& at, std::vector<int>& out)
{
	out.clear();
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		for (const EmpiresSnapshotPoint& c : GetEmpiresWorldSnapshot().crates)
			if (c.team == team && Dist2D(c.origin, at) < kCrateRadius && std::fabs(c.origin.z - at.z) < kCrateHeight)
				out.push_back(c.entIndex + c.serial * 4096);
		return;
	}
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (IsOwnCrateNear(e, team, at))
			out.push_back(CrateKey(i, e));
	}
}

// Success signal: an own-team crate on our level that was not there before the attempt.
bool NewOwnCrateNear(int team, const Vector& at, const std::vector<int>& before)
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		for (const EmpiresSnapshotPoint& c : GetEmpiresWorldSnapshot().crates)
		{
			if (c.team == team && Dist2D(c.origin, at) < kCrateRadius && std::fabs(c.origin.z - at.z) < kCrateHeight &&
				std::find(before.begin(), before.end(), c.entIndex + c.serial * 4096) == before.end())
				return true;
		}
		return false;
	}
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (IsOwnCrateNear(e, team, at) && std::find(before.begin(), before.end(), CrateKey(i, e)) == before.end())
			return true;
	}
	return false;
}

float Dist2DToBox(const Vector& p, const Vector& mins, const Vector& maxs, const Vector& fallbackOrigin)
{
	if (maxs.x > mins.x && maxs.y > mins.y)
	{
		const float cx = (std::max)(mins.x, (std::min)(p.x, maxs.x));
		const float cy = (std::max)(mins.y, (std::min)(p.y, maxs.y));
		const float dx = p.x - cx;
		const float dy = p.y - cy;
		return std::sqrt(dx * dx + dy * dy);
	}
	return Dist2D(p, fallbackOrigin);
}

void HasNearbyFriendlyCrateOrArmory(int team, const Vector& at, float crateRadius, float armoryRadius,
	bool& outHasCrate, bool& outHasArmory)
{
	outHasCrate = false;
	outHasArmory = false;
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
		for (const EmpiresSnapshotPoint& c : snap.crates)
		{
			if (c.team == team && Dist2D(c.origin, at) <= crateRadius &&
				std::fabs(c.origin.z - at.z) <= EmpiresAmmoResupply::kExistingSourceHeight)
			{
				outHasCrate = true;
				break;
			}
		}
		for (const EmpiresSnapshotBuilding& b : snap.buildings)
		{
			if (b.team == team && b.isArmory && b.fullyBuilt &&
				std::fabs(b.origin.z - at.z) <= EmpiresAmmoResupply::kExistingSourceHeight &&
				Dist2DToBox(at, b.worldMins, b.worldMaxs, b.origin) <= armoryRadius)
			{
				outHasArmory = true;
				break;
			}
		}
		return;
	}
	if (engine == nullptr || gpGlobals == nullptr)
		return;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
			continue;
		const char* cls = e->GetClassName();
		if (!outHasCrate && std::strcmp(cls, "emp_eng_crate") == 0 && CClassInterface::getTeam(e) == team)
		{
			const Vector c = CBotGlobals::entityOrigin(e);
			if (Dist2D(c, at) <= crateRadius && std::fabs(c.z - at.z) <= EmpiresAmmoResupply::kExistingSourceHeight)
				outHasCrate = true;
		}
		else if (!outHasArmory && std::strstr(cls, "armory") != nullptr && CClassInterface::getTeam(e) == team)
		{
			const Vector b = CBotGlobals::entityOrigin(e);
			if (Dist2D(b, at) <= armoryRadius && std::fabs(b.z - at.z) <= EmpiresAmmoResupply::kExistingSourceHeight)
				outHasArmory = true;
		}
		if (outHasCrate && outHasArmory)
			break;
	}
}

void SnapshotCallerActiveAmmo(edict_t* player, int& outAmmoType, int& outReserve)
{
	outAmmoType = -1;
	outReserve = -1;
	if (player == nullptr || player->IsFree())
		return;
	edict_t* weapon = CClassInterface::getCurrentWeapon(player);
	int secondary = -1;
	if (weapon != nullptr && !weapon->IsFree())
		CClassInterface::getAmmoTypes(weapon, &outAmmoType, &secondary);
	const int* ammo = CClassInterface::getAmmoList(player);
	if (ammo != nullptr && outAmmoType >= 0 && outAmmoType < MAX_AMMO_TYPES)
		outReserve = ammo[outAmmoType];
}

int CollectTeammateAmmoSamples(edict_t* player, EmpiresAmmoResupply::WeaponAmmoSample* out, int maxSamples)
{
	if (player == nullptr || player->IsFree() || out == nullptr || maxSamples <= 0)
		return 0;
	const CBaseHandle* weapons = CClassInterface::getWeaponList(player);
	const int* ammo = CClassInterface::getAmmoList(player);
	if (weapons == nullptr || ammo == nullptr)
		return 0;
	int count = 0;
	auto appendType = [&](int ammoType) {
		if (ammoType <= 0 || ammoType >= MAX_AMMO_TYPES || count >= maxSamples)
			return;
		for (int k = 0; k < count; ++k)
			if (out[k].ammoType == ammoType)
				return;
		out[count].ammoType = ammoType;
		out[count].reserve = ammo[ammoType];
		++count;
	};
	for (int slot = 0; slot < MAX_WEAPONS && count < maxSamples; ++slot)
	{
		edict_t* w = EmpiresCarriedWeapon(weapons[slot]);
		if (w == nullptr)
			continue;
		int primary = -1;
		int secondary = -1;
		CClassInterface::getAmmoTypes(w, &primary, &secondary);
		appendType(primary);
		appendType(secondary);
	}
	return count;
}

int SelectPreferredEngineerForHumanCall(int team, const Vector& callerPos, float maxRange, float& outBestDist)
{
	outBestDist = 1.0e9f;
	if (engine == nullptr || gpGlobals == nullptr)
		return -1;
	const float now = gpGlobals->curtime;
	EmpiresAmmoResupply::EngineerCallCandidate cands[RCBOT_MAXPLAYERS];
	int count = 0;
	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		CBot* base = CBots::getBot(slot);
		if (base == nullptr || !base->inUse() || base->getEdict() == nullptr || base->getEdict()->IsFree())
			continue;
		CBotEmpires* bot = static_cast<CBotEmpires*>(base);
		if (bot->getTeam() != team || !bot->isEmpiresEngineerClass())
			continue;
		IPlayerInfo* pinfo = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(bot->getEdict()) : nullptr;
		if (pinfo == nullptr || pinfo->IsDead() || pinfo->IsInAVehicle())
			continue;
		const int uid = engine->GetPlayerUserId(bot->getEdict());
		if (uid <= 0)
			continue;
		const EmpiresActionArbitration::StateSnapshot snap = bot->captureEmpiresActionOwnerSnapshot();
		const bool eligible = snap.alive && !snap.inVehicle && !snap.vehicleOwnsBot &&
			!snap.reviveActive && snap.buildAssignStage == 0 && snap.deployStage < 2 &&
			!snap.turretRefineryPlacingOrUpgrading && !bot->hasActiveHumanCommanderOrder() &&
			snap.commanderEntryStage == 0 && !snap.lawlietActive && !snap.barracksRepairActive;
		const bool onCooldown = bot->isEmpiresSupplyCrateOnCooldown(now);
		const bool outOfLeash = EmpiresIsEngibot(bot->getEdict()) &&
			!EmpiresEngibotWithinLeash(bot->getEdict(), callerPos);
		const float dist = Dist2D(bot->getOrigin(), callerPos);
		cands[count++] = { uid, dist, eligible, onCooldown, outOfLeash };
	}
	const int bestUid = EmpiresAmmoResupply::SelectNearestEngineerForCall(cands, count, maxRange);
	if (bestUid > 0)
	{
		for (int i = 0; i < count; ++i)
			if (cands[i].userId == bestUid)
			{
				outBestDist = cands[i].dist2D;
				break;
			}
	}
	return bestUid;
}

// A live call whose driver still sits alive in that vehicle (or whose infantry caller is alive on foot).
edict_t* RequestTarget(const CBotEmpires* bot, const EmpiresAmmoRequest* r)
{
	if (r == nullptr || r->vehicle <= 0 || gpGlobals->curtime > r->until)
		return nullptr;
	if (r->infantry)
	{
		edict_t* caller = CBotGlobals::playerByUserId(r->driverUserId);
		if (!caller || caller->IsFree() || engine->IndexOfEdict(caller) != r->vehicle ||
			!CBotGlobals::entityIsAlive(caller) || PlayerInCommanderMode(caller) ||
			EmpiresVehiclePlayerVehicle(bot, caller) >= 0 ||
			CClassInterface::getTeam(caller) != CClassInterface::getTeam(bot->getEdict()))
			return nullptr;
		return caller;
	}
	edict_t* e = engine->PEntityOfEntIndex(r->vehicle);
	if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr || std::strcmp(e->GetClassName(), "emp_vehicle") != 0)
		return nullptr;
	edict_t* driver = r->driverUserId >= 0 ? CBotGlobals::playerByUserId(r->driverUserId) : nullptr;
	if (driver == nullptr || !CBotGlobals::entityIsAlive(driver) || EmpiresVehiclePlayerVehicle(bot, driver) != r->vehicle)
		return nullptr;
	return e;
}

// The nearest live explicit call that no other engineer holds (or that this engineer is strictly
// closer to while the holder is still walking in stage 1). Proactive slots are never picked here.
EmpiresAmmoRequest* OpenRequest(CBotEmpires* bot, int team, int userId, const Vector& from, float& dist,
	bool servable = false)
{
	EmpiresAmmoRequest* slots = EmpiresAmmoRequests(team);
	EmpiresAmmoRequest* best = nullptr;
	float bestRank = 1.0e9f;
	dist = 1.0e9f;
	const float now = gpGlobals->curtime;
	for (int i = 0; i < kEmpiresAmmoRequestSlots; ++i)
	{
		EmpiresAmmoRequest& r = slots[i];
		if (r.proactive)
			continue;
		edict_t* e = RequestTarget(bot, &r);
		if (e == nullptr)
			continue;
		const Vector targetPos = CBotGlobals::entityOrigin(e);
		const float d = Dist2D(from, targetPos);
		const float maxRange = r.infantry
			? EmpiresAmmoResupply::kHumanInfantryCallRange
			: EmpiresAmmoResupply::kVehicleCallSearchRange;
		if (d > maxRange)
			continue;
		// Respect short preferred-engineer selection window for human infantry calls so the nearest
		// free engineer takes it on tick 0 instead of whichever bot slot ticks first.
		if (r.infantry && r.preferredEngineerUserId > 0 && r.preferredEngineerUserId != userId &&
			now <= r.preferredUntil)
			continue;
		const bool heldByOther = (r.engineerUserId >= 0 && r.engineerUserId != userId && now <= r.claimUntil);
		if (heldByOther)
		{
			if (!r.infantry || !EmpiresAmmoResupply::ShouldCloserEngineerTakeOver(d, r.claimDist, r.claimStage))
				continue;
		}
		if (servable)
		{
			const bool isHumanReq = r.infantry || EmpiresIsHumanUserId(r.driverUserId);
			const bool heldByOrder = isHumanReq ? bot->hasActiveHumanCommanderOrder() : bot->commanderOrderHoldsFrom(e);
			if (heldByOrder ||
				(EmpiresIsEngibot(bot->getEdict()) && !EmpiresEngibotWithinLeash(bot->getEdict(), targetPos)))
				continue;
			// If an own-team crate is already right at the human caller's feet, skip duplicate walk.
			if (r.infantry)
			{
				bool hasCrate = false;
				bool hasArmory = false;
				HasNearbyFriendlyCrateOrArmory(team, targetPos,
					EmpiresAmmoResupply::kExplicitHumanCrateSkipRadius, 0.0f, hasCrate, hasArmory);
				if (hasCrate)
					continue;
			}
		}
		// TODO 8.3: humans first; dist stays the real distance for the caller.
		const bool human = rcbot_empires_humans_first.GetBool() && (r.infantry || EmpiresIsHumanUserId(r.driverUserId));
		const float rank = human ? d - 8000.0f : d;
		if (best == nullptr || rank < bestRank)
		{
			bestRank = rank;
			dist = d;
			best = &r;
		}
	}
	return best;
}
} // namespace

void EmpiresAmmoResupplyLevelReset()
{
	for (auto& tbl : s_proactiveClaims)
		tbl.Reset();
}

bool CBotEmpires::isEmpiresSupplyCrateOnCooldown(float now) const
{
	if (m_pEdict == nullptr || m_pEdict->IsFree())
		return false;
	float nextSupply = 0.0f;
	return readEmpiresFloatProperty(m_pEdict, "m_flEngineerNextSupply", nextSupply) && nextSupply > now;
}

void EmpiresRecordInfantryAmmoCall(edict_t* player, int targetEntIdx)
{
	if (player == nullptr || player->IsFree() || engine == nullptr || gpGlobals == nullptr)
		return;
	if (!EmpiresIsHuman(player))
		return;
	IPlayerInfo* info = playerinfomanager ? playerinfomanager->GetPlayerInfo(player) : nullptr;
	if (!info || info->IsDead() ||
		(info->GetTeamIndex() != EMP_TEAM_NF && info->GetTeamIndex() != EMP_TEAM_BE))
		return;
	const int team = info->GetTeamIndex();
	const float now = gpGlobals->curtime;

	// Squad Leader F->Resupply (emp_menu_command 14) may target a friendly teammate or vehicle.
	edict_t* target = player;
	if (targetEntIdx > 0 && targetEntIdx < gpGlobals->maxEntities)
	{
		edict_t* cand = engine->PEntityOfEntIndex(targetEntIdx);
		if (cand != nullptr && !cand->IsFree() && CClassInterface::getTeam(cand) == team)
		{
			if (cand->GetClassName() != nullptr && std::strcmp(cand->GetClassName(), "emp_vehicle") == 0)
			{
				const int callerUid = engine->GetPlayerUserId(player);
				EmpiresAmmoRequest* call = EmpiresAmmoRequestForVehicle(team, targetEntIdx, true);
				if (call != nullptr)
				{
					call->proactive = false;
					call->infantry = false;
					if (call->driverUserId <= 0)
						call->driverUserId = callerUid;
					call->createdAt = now;
					call->until = now + 45.0f;
					RCBOT_DIAG("[RCBOT2] ammo-call human-vehicle userid=%d veh=%d team=%d\n",
						callerUid, targetEntIdx, team);
				}
				return;
			}
			if (targetEntIdx <= gpGlobals->maxClients && CBotGlobals::entityIsAlive(cand) && !PlayerInCommanderMode(cand))
				target = cand;
		}
	}

	IPlayerInfo* targetInfo = playerinfomanager ? playerinfomanager->GetPlayerInfo(target) : nullptr;
	if (!targetInfo || targetInfo->IsDead())
		return;
	const int uid = engine->GetPlayerUserId(target);

	// Humans seated in a vehicle pressing V->Ammo (29) or F->Resupply (14) record a vehicle ammo call.
	const int vehIdx = EmpiresVehiclePlayerVehicle(nullptr, target);
	if (targetInfo->IsInAVehicle() || vehIdx > 0)
	{
		if (vehIdx <= 0 || vehIdx >= gpGlobals->maxEntities)
			return;
		edict_t* veh = engine->PEntityOfEntIndex(vehIdx);
		if (veh == nullptr || veh->IsFree() || veh->GetClassName() == nullptr ||
			std::strcmp(veh->GetClassName(), "emp_vehicle") != 0)
			return;
		EmpiresAmmoRequest* call = EmpiresAmmoRequestForVehicle(team, vehIdx, true);
		if (!call)
			return;
		if (call->infantry || call->proactive || call->driverUserId != uid)
		{
			call->engineerUserId = -1;
			call->claimUntil = 0.0f;
			call->claimDist = 1.0e9f;
			call->claimStage = 0;
			call->infantry = false;
			call->proactive = false;
			call->driverUserId = uid;
		}
		call->createdAt = now;
		call->until = now + 45.0f;
		RCBOT_DIAG("[RCBOT2] ammo-call human-vehicle userid=%d veh=%d team=%d\n", uid, vehIdx, team);
		return;
	}

	if (PlayerInCommanderMode(target))
		return;

	const int entIdx = engine->IndexOfEdict(target);
	EmpiresAmmoRequest* call = EmpiresAmmoRequestForVehicle(team, entIdx, true);
	if (!call)
		return;

	const bool freshSlot = (!call->infantry || call->proactive || call->driverUserId != uid);
	if (freshSlot)
	{
		call->engineerUserId = -1;
		call->claimUntil = 0.0f;
		call->claimDist = 1.0e9f;
		call->claimStage = 0;
	}
	call->infantry = true;
	call->proactive = false;
	call->driverUserId = uid;
	SnapshotCallerActiveAmmo(target, call->ammoType, call->reserveBefore);
	call->createdAt = now;
	call->until = now + EmpiresAmmoResupply::kHumanInfantryCallBaseDuration;

	// Pick the nearest eligible friendly engineer on foot within sensible range immediately so
	// a far engineer in an earlier bot slot cannot claim & lock out a nearby engineer.
	const Vector callerPos = CBotGlobals::entityOrigin(target);
	float bestDist = 1.0e9f;
	const int preferredUid = SelectPreferredEngineerForHumanCall(
		team, callerPos, EmpiresAmmoResupply::kHumanInfantryCallRange, bestDist);
	if (preferredUid > 0)
	{
		const bool holderActive = (call->engineerUserId > 0 && now <= call->claimUntil);
		if (!holderActive ||
			(call->engineerUserId != preferredUid &&
				EmpiresAmmoResupply::ShouldCloserEngineerTakeOver(bestDist, call->claimDist, call->claimStage)))
		{
			call->preferredEngineerUserId = preferredUid;
			call->preferredUntil = now + EmpiresAmmoResupply::kHumanInfantryPreferredGrace;
		}
	}
	RCBOT_DIAG("[RCBOT2] ammo-call human-infantry userid=%d ent=%d team=%d reserve=%d ammo_type=%d preferred=%d best_dist=%.0f\n",
		uid, entIdx, team, call->reserveBefore, call->ammoType, preferredUid,
		preferredUid > 0 ? bestDist : -1.0f);
}

void CBotEmpires::abortEmpiresAmmoCrate(const char* reason)
{
	const char* why = (reason != nullptr && reason[0] != '\0') ? reason : "preempted";
	if (m_ammoCrate.stage != 0)
	{
		const int userId = (engine != nullptr && m_pEdict != nullptr && !m_pEdict->IsFree())
			? engine->GetPlayerUserId(m_pEdict) : -1;
		const int team = getTeam();
		EmpiresAmmoRequest* r = EmpiresAmmoRequestForVehicle(team, m_ammoCrate.vehicle, false);
		if (r != nullptr && r->engineerUserId == userId)
		{
			if (r->proactive)
				*r = EmpiresAmmoRequest();
			else
			{
				r->engineerUserId = -1;
				r->claimUntil = 0.0f;
				r->claimDist = 1.0e9f;
				r->claimStage = 0;
			}
		}
		if (m_ammoCrate.receiverUserId > 0 && userId > 0)
			s_proactiveClaims[ClampTeamSlot(team)].ReleaseClaim(m_ammoCrate.receiverUserId, userId);
		RCBOT_DIAG("[RCBOT2] ammo-crate end userid=%d veh=%d reason=preempted-%s tries=%d\n",
			userId, m_ammoCrate.vehicle, why, m_ammoCrate.tries);
		if (m_ammoCrate.stage >= 3 && m_pButtons != nullptr)
			m_pButtons->letGo(IN_ATTACK);
		m_ammoCrate.stage = 0;
		m_ammoCrate.vehicle = -1;
		m_ammoCrate.receiverUserId = -1;
		m_ammoCrate.move = false;
	}
	if (isEmpiresEngineerResupplyActionActive())
		failEmpiresEngineerResupplyAction(why);
}

bool CBotEmpires::handleEmpiresAmmoRequest()
{
	const char* busy = gpGlobals == nullptr || engine == nullptr || m_pPlayerInfo == nullptr || m_pPlayerInfo->IsDead() ||
		!isEmpiresEngineerClass() ? "" : empiresVehicleOwnsBot() ? "vehicle" : m_revive.target != 0 ? "revive" :
		m_buildAssign.stage > 0 ? "build-assign" : m_deploy.stage >= 2 ? "deploy" :
		commanderDutyBlocksSideTasks() ? "commander" : m_turretBuild.armed || m_turretBuild.building > 0 ? "turret" : nullptr;
	if (busy != nullptr)
	{
		float openDist = 0.0f;
		if (busy[0] != '\0' && gpGlobals->curtime >= m_ammoCrate.nextNav + 10.0f &&
			OpenRequest(this, getTeam(), engine->GetPlayerUserId(m_pEdict), getOrigin(), openDist) != nullptr)
		{
			m_ammoCrate.nextNav = gpGlobals->curtime;
			RCBOT_DIAG("[RCBOT2] ammo-crate busy userid=%d reason=%s\n", engine->GetPlayerUserId(m_pEdict), busy);
		}
		if (m_ammoCrate.stage != 0)
			abortEmpiresAmmoCrate(busy[0] != '\0' ? busy : "ineligible");
		return false;
	}
	const float now = gpGlobals->curtime;
	const int team = getTeam();
	const int userId = engine->GetPlayerUserId(m_pEdict);
	EmpiresAmmoRequest* req = m_ammoCrate.stage != 0 ? EmpiresAmmoRequestForVehicle(team, m_ammoCrate.vehicle, false) : nullptr;

	auto stop = [&](const char* reason, float pause) {
		RCBOT_DIAG("[RCBOT2] ammo-crate end userid=%d veh=%d reason=%s tries=%d\n", userId, m_ammoCrate.vehicle, reason,
			m_ammoCrate.tries);
		if (req != nullptr && req->engineerUserId == userId)
		{
			if (req->proactive)
				*req = EmpiresAmmoRequest();
			else
			{
				req->engineerUserId = -1;
				req->claimUntil = 0.0f;
				req->claimDist = 1.0e9f;
				req->claimStage = 0;
			}
		}
		if (m_ammoCrate.receiverUserId > 0)
			s_proactiveClaims[ClampTeamSlot(team)].ReleaseClaim(m_ammoCrate.receiverUserId, userId);
		m_ammoCrate.stage = 0;
		m_ammoCrate.vehicle = -1;
		m_ammoCrate.receiverUserId = -1;
		m_ammoCrate.move = false;
		m_ammoCrate.nextSearch = now + pause;
		cancelNavigationAttempt("ammo-crate-end");
		return false;
	};

	if (m_ammoCrate.stage == 0)
	{
		if (now < m_ammoCrate.nextSearch)
			return false;
		float dist = 0.0f;
		req = OpenRequest(this, team, userId, getOrigin(), dist, true);
		if (req != nullptr)
		{
			float nextSupply = 0.0f;
			if (readEmpiresFloatProperty(m_pEdict, "m_flEngineerNextSupply", nextSupply) && nextSupply > now)
			{
				m_ammoCrate.nextSearch = now + 2.0f;
				return false; // cooldown: another engineer may take it
			}
			releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::AMMO_CRATE_PLACE, "ammo-crate");
			req->engineerUserId = userId;
			req->claimUntil = now + 3.0f;
			req->claimDist = dist;
			req->claimStage = 1;
			if (req->preferredEngineerUserId == userId)
				req->preferredUntil = 0.0f;
			m_ammoCrate.stage = 1;
			m_ammoCrate.vehicle = req->vehicle;
			m_ammoCrate.receiverUserId = req->infantry ? req->driverUserId : -1;
			m_ammoCrate.tries = 0;
			m_ammoCrate.move = false;
			m_ammoCrate.nextNav = 0.0f;
			m_ammoCrate.stageAt = now;
			m_ammoCrate.bestDist = dist;
			m_ammoCrate.progressAt = now;
			RCBOT_DIAG("[RCBOT2] ammo-crate start userid=%d veh=%d infantry=%d dist=%.0f\n",
				userId, req->vehicle, req->infantry ? 1 : 0, dist);
		}
		else
		{
			// No explicit call open: check guarded proactive pass-by drop for nearby low-ammo teammates on foot.
			float nextSupply = 0.0f;
			const bool supplyOnCooldown = readEmpiresFloatProperty(m_pEdict, "m_flEngineerNextSupply", nextSupply) &&
				nextSupply > now;
			const EmpiresActionArbitration::StateSnapshot snap = captureEmpiresActionOwnerSnapshot();
			EmpiresAmmoResupply::ProactiveEngineerGuardInput guard;
			guard.alive = snap.alive;
			guard.isEngineer = isEmpiresEngineerClass();
			guard.inVehicle = snap.inVehicle;
			guard.vehicleOwnsBot = snap.vehicleOwnsBot;
			guard.supplyOnCooldown = supplyOnCooldown;
			guard.enemyInSight = snap.enemyVisible;
			guard.combatEngaged = snap.combatEngaged;
			guard.skirmishPhase = snap.skirmishPhase;
			guard.buildAssignCoverSprint = snap.buildAssignCoverSprint;
			guard.coverScheduleActive = snap.coverScheduleActive;
			guard.shakenActive = m_shaken.active;
			guard.commanderDutyBlocked = commanderDutyBlocksSideTasks();
			guard.hasHumanCommanderOrder = hasActiveHumanCommanderOrder();
			guard.commanderMoveActive = snap.commanderMoveActive;
			guard.squadSpatialMoveActive = snap.squadSpatialMoveActive;
			guard.higherEngineerDutyActive =
				snap.barracksRepairActive || snap.buildAssignStage > 0 || snap.deployStage > 0 ||
				snap.reviveActive || snap.healActive || snap.turretRefineryActive ||
				snap.wreckClearAttacking || snap.deconstructAttacking || snap.buildingActionMode != 0 ||
				snap.ammoCrateStage > 0 || snap.engineerResupplyActionActive ||
				snap.commanderEntryStage > 0 || snap.lawlietActive;

			if (!EmpiresAmmoResupply::CanEngineerDropProactively(guard))
			{
				m_ammoCrate.nextSearch = now + 1.0f;
				return false;
			}

			const Vector myPos = getOrigin();
			const int selfIdx = engine->IndexOfEdict(m_pEdict);
			const bool engibot = EmpiresIsEngibot(m_pEdict);
			const EmpiresSquadDoctrine::EngineerDoctrineProfile engDoc = getEmpiresEngineerSupportDoctrine();
			int mySquad = 0;
			if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", mySquad) || mySquad < 0)
				mySquad = 0;
			EmpiresAmmoResupply::ProactiveReceiverCandidate cands[RCBOT_MAXPLAYERS];
			int candCount = 0;

			for (int i = 1; i <= gpGlobals->maxClients && candCount < RCBOT_MAXPLAYERS; ++i)
			{
				if (i == selfIdx)
					continue;
				edict_t* p = engine->PEntityOfEntIndex(i);
				if (p == nullptr || p->IsFree() || CClassInterface::getTeam(p) != team)
					continue;
				IPlayerInfo* pinfo = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(p) : nullptr;
				if (pinfo == nullptr || !pinfo->IsConnected() || pinfo->IsDead() || pinfo->IsHLTV() ||
					pinfo->IsInAVehicle() || PlayerInCommanderMode(p) ||
					EmpiresVehiclePlayerVehicle(this, p) >= 0)
					continue;
				const Vector pos = CBotGlobals::entityOrigin(p);
				const float d2d = Dist2D(myPos, pos);
				const float dz = std::fabs(pos.z - myPos.z);
				if (d2d > EmpiresAmmoResupply::kProactiveDropRange ||
					dz > EmpiresAmmoResupply::kProactiveMaxHeightDiff)
					continue;
				const int targetUid = engine->GetPlayerUserId(p);
				if (targetUid <= 0)
					continue;
				int cls = -1;
				bool clsDes = false;
				bool clsDesKnown = false;
				const char* clsProp = nullptr;
				readEmpiresClass(p, cls, clsDes, clsDesKnown, clsProp);

				EmpiresAmmoResupply::WeaponAmmoSample samples[16];
				const int sampleCount = CollectTeammateAmmoSamples(p, samples, 16);
				const EmpiresAmmoResupply::AmmoNeedAssessment need =
					EmpiresAmmoResupply::AssessTeammateAmmoNeed(cls, samples, sampleCount);
				if (!need.needsAmmo)
					continue;

				bool hasCrate = false;
				bool hasArmory = false;
				HasNearbyFriendlyCrateOrArmory(team, pos,
					EmpiresAmmoResupply::kExistingSourceRadius,
					EmpiresAmmoResupply::kExistingSourceRadius,
					hasCrate, hasArmory);

				int targetSquad = 0;
				const bool sameSquad = mySquad > 0 && readEmpiresEntityIntProperty(p, "m_iSquad", targetSquad) &&
					targetSquad == mySquad;

				EmpiresAmmoResupply::ProactiveReceiverCandidate c;
				c.receiverEntIndex = i;
				c.receiverUserId = targetUid;
				c.isHuman = EmpiresIsHuman(p);
				c.dist2D = d2d;
				c.absDz = dz;
				c.x = pos.x;
				c.y = pos.y;
				c.z = pos.z;
				c.need = need;
				c.hasNearbyFriendlyCrate = hasCrate;
				c.hasNearbyFriendlyArmory = hasArmory;
				c.engibotOutOfLeash = engibot && !EmpiresEngibotWithinLeash(m_pEdict, pos);
				c.squadDoctrineBonus = sameSquad ? engDoc.proactiveAmmoSquadBonus : 0.0f;
				cands[candCount++] = c;
			}

			EmpiresAmmoResupply::ReceiverClaimTable& claimTable = s_proactiveClaims[ClampTeamSlot(team)];
			const int pickIdx = EmpiresAmmoResupply::SelectBestProactiveReceiver(
				guard, cands, candCount, claimTable, userId, now);
			if (pickIdx < 0)
			{
				m_ammoCrate.nextSearch = now + 1.2f;
				return false;
			}

			const EmpiresAmmoResupply::ProactiveReceiverCandidate& pick = cands[pickIdx];
			if (!claimTable.TryClaim(pick.receiverUserId, pick.x, pick.y, pick.z, userId, now))
			{
				m_ammoCrate.nextSearch = now + 1.2f;
				return false;
			}

			req = EmpiresAmmoRequestForVehicle(team, pick.receiverEntIndex, true);
			if (req == nullptr)
			{
				claimTable.ReleaseClaim(pick.receiverUserId, userId);
				m_ammoCrate.nextSearch = now + 1.2f;
				return false;
			}
			// Never hijack an explicit live call for the same receiver.
			if (req->vehicle == pick.receiverEntIndex && now <= req->until && !req->proactive && req->driverUserId > 0)
			{
				claimTable.ReleaseClaim(pick.receiverUserId, userId);
				m_ammoCrate.nextSearch = now + 0.5f;
				return false;
			}

			req->infantry = true;
			req->proactive = true;
			req->driverUserId = pick.receiverUserId;
			req->ammoType = pick.need.triggerAmmoType;
			req->reserveBefore = pick.need.triggerReserve;
			req->createdAt = now;
			req->until = now + EmpiresAmmoResupply::kProactiveClaimDuration;
			req->engineerUserId = userId;
			req->claimUntil = now + 3.0f;
			req->claimDist = pick.dist2D;
			req->claimStage = 1;
			req->preferredEngineerUserId = -1;
			req->preferredUntil = 0.0f;

			releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::AMMO_CRATE_PLACE, "ammo-crate-proactive");
			m_ammoCrate.stage = 1;
			m_ammoCrate.vehicle = req->vehicle;
			m_ammoCrate.receiverUserId = pick.receiverUserId;
			m_ammoCrate.tries = 0;
			m_ammoCrate.move = false;
			m_ammoCrate.nextNav = 0.0f;
			m_ammoCrate.stageAt = now;
			m_ammoCrate.bestDist = pick.dist2D;
			m_ammoCrate.progressAt = now;
			RCBOT_DIAG("[RCBOT2] ammo-crate proactive-start userid=%d target_userid=%d ent=%d human=%d dist=%.0f reason=%s ammo_type=%d reserve=%d\n",
				userId, pick.receiverUserId, pick.receiverEntIndex, pick.isHuman ? 1 : 0, pick.dist2D,
				EmpiresAmmoResupply::AmmoNeedReasonName(pick.need.reason),
				pick.need.triggerAmmoType, pick.need.triggerReserve);
		}
	}

	// The driver clears the call as soon as it sees the crate: check our result first.
	if (m_ammoCrate.stage == 4 && NewOwnCrateNear(team, getOrigin(), m_ammoCrate.before))
	{
		const bool isInfantry = (req != nullptr && req->infantry) || m_ammoCrate.receiverUserId > 0;
		const bool isProactive = (req != nullptr && req->proactive);
		RCBOT_DIAG("[RCBOT2] ammo-crate placed userid=%d veh=%d infantry=%d proactive=%d tries=%d\n",
			userId, m_ammoCrate.vehicle, isInfantry ? 1 : 0, isProactive ? 1 : 0, m_ammoCrate.tries);
		if (isInfantry)
		{
			const int recUid = (req != nullptr && req->driverUserId > 0) ? req->driverUserId : m_ammoCrate.receiverUserId;
			const Vector dropPos = getOrigin();
			s_proactiveClaims[ClampTeamSlot(team)].MarkPlaced(recUid, dropPos.x, dropPos.y, dropPos.z, userId, now);
		}
		if (req != nullptr && (req->engineerUserId == userId || req->proactive || req->infantry))
			*req = EmpiresAmmoRequest();
		m_ammoCrate.stage = 0;
		m_ammoCrate.vehicle = -1;
		m_ammoCrate.receiverUserId = -1;
		m_ammoCrate.move = false;
		m_ammoCrate.nextSearch = now + 5.0f;
		return false;
	}

	edict_t* vehicle = RequestTarget(this, req);
	if (vehicle == nullptr)
		return stop("call-gone", 3.0f);
	const bool isHumanReq = req != nullptr && !req->proactive && (req->infantry || EmpiresIsHumanUserId(req->driverUserId));
	if (isHumanReq ? hasActiveHumanCommanderOrder() : commanderOrderHoldsFrom(vehicle))
		return stop("order", 5.0f);
	EmpiresAmmoRequest& r = *req;

	const Vector origin = getOrigin();
	const Vector at = CBotGlobals::entityOrigin(vehicle);
	const float dist2D = Dist2D(origin, at);
	const float dist = r.infantry ? (origin - at).Length() : dist2D;

	// Guard active proactive drops against sudden combat, cover, nearby crate/armory, or target running away.
	if (r.proactive)
	{
		bool hasCrate = false;
		bool hasArmory = false;
		if (m_ammoCrate.stage <= 2)
		{
			HasNearbyFriendlyCrateOrArmory(team, at,
				EmpiresAmmoResupply::kExistingSourceRadius,
				EmpiresAmmoResupply::kExistingSourceRadius,
				hasCrate, hasArmory);
		}
		const bool enemyVisible = m_pEnemy.get() != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY);
		const char* abortWhy = nullptr;
		if (EmpiresAmmoResupply::ShouldAbortActiveProactiveDrop(
			enemyVisible, m_footCombat.engaged, m_hurtCover.coverScheduleActive || m_shaken.active,
			dist2D, hasCrate, hasArmory, m_ammoCrate.stage, &abortWhy))
		{
			return stop(abortWhy != nullptr ? abortWhy : "proactive-abort", 5.0f);
		}
		s_proactiveClaims[ClampTeamSlot(team)].RenewClaim(r.driverUserId, at.x, at.y, at.z, userId, now, 3.0f);
		if (now < r.createdAt + 16.0f)
			r.until = (std::max)(r.until, now + 4.0f);
	}
	else if (r.infantry && (r.engineerUserId == userId || r.engineerUserId < 0))
	{
		const int* ammo = CClassInterface::getAmmoList(vehicle);
		if (ammo != nullptr && r.reserveBefore >= 0 && r.ammoType >= 0 && r.ammoType < MAX_AMMO_TYPES &&
			ammo[r.ammoType] > r.reserveBefore)
		{
			r.until = now - 1.0f;
			return stop("reserve-increased", 3.0f);
		}
		// Keep explicit human infantry call alive while the claiming engineer is actively closing distance.
		if (m_ammoCrate.stage == 1 && (now - m_ammoCrate.progressAt) < 10.0f)
		{
			const float maxEnd = r.createdAt + EmpiresAmmoResupply::kHumanInfantryCallMaxDuration;
			r.until = (std::min)(maxEnd, (std::max)(r.until, now + EmpiresAmmoResupply::kHumanInfantryCallClaimGrace));
		}
		if (m_ammoCrate.stage == 1 && dist2D < 400.0f)
		{
			bool hasCrate = false;
			bool hasArmory = false;
			HasNearbyFriendlyCrateOrArmory(team, at,
				EmpiresAmmoResupply::kExplicitHumanCrateSkipRadius, 0.0f, hasCrate, hasArmory);
			if (hasCrate)
			{
				r.until = now - 1.0f;
				return stop("crate-already-near", 3.0f);
			}
		}
	}

	if (now - m_ammoCrate.stageAt > (m_ammoCrate.stage == 1 ? 120.0f : 6.0f))
		return stop(m_ammoCrate.stage == 1 ? "walk-timeout" : "place-timeout", 20.0f);
	// Back after death, a repair job, a seat, or closer-engineer takeover: another engineer may hold the call.
	if (r.engineerUserId >= 0 && r.engineerUserId != userId && now <= r.claimUntil)
		return stop("claimed-other", 5.0f);
	r.engineerUserId = userId;
	r.claimUntil = now + 3.0f;
	r.claimDist = dist2D;
	r.claimStage = m_ammoCrate.stage;

	auto enterStage2 = [&]() {
		haltEmpiresFootLocomotion("ammo-crate-place");
		m_ammoCrate.stage = 2;
		m_ammoCrate.stageAt = now;
		m_ammoCrate.nextNav = 0.0f;
		r.claimStage = 2;
	};

	// After a miss: walk to a new spot right beside the vehicle/player.
	if (m_ammoCrate.stage == 1 && m_ammoCrate.move)
	{
		const float left = Dist2D(origin, m_ammoCrate.stand);
		if (left > 40.0f && now - m_ammoCrate.stageAt < 12.0f)
		{
			if (now >= m_ammoCrate.nextNav)
			{
				m_ammoCrate.nextNav = now + 3.0f;
				if (m_navGoal.active)
					endEmpiresNavmeshGoal("drop", "ammo-crate", 0.0f);
				cancelNavigationAttempt("ammo-crate-respot");
				if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
					m_pSchedules->freeMemory();
				if (left < 200.0f || !requestNavigation(m_ammoCrate.stand, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
					setMoveTo(m_ammoCrate.stand);
			}
			if (left < 200.0f)
				setMoveTo(m_ammoCrate.stand);
			return true;
		}
		m_ammoCrate.move = false;
		RCBOT_DIAG("[RCBOT2] ammo-crate respot userid=%d veh=%d left=%.0f\n", userId, m_ammoCrate.vehicle, left);
		enterStage2();
	}
	else if (m_ammoCrate.stage == 1)
	{
		const float placeReach = !r.infantry ? kPlaceRange
			: (r.proactive ? EmpiresAmmoResupply::kProactivePlaceRange : EmpiresAmmoResupply::kInfantryPlaceRange);
		if (dist > placeReach)
		{
			// No 200 units gained for 20 s: give the call up; another engineer or the pad takes over.
			if (dist < m_ammoCrate.bestDist - 200.0f)
			{
				m_ammoCrate.bestDist = dist;
				m_ammoCrate.progressAt = now;
			}
			else if (now - m_ammoCrate.progressAt > (r.proactive ? 8.0f : 20.0f) && (r.infantry || dist >= 900.0f))
			{
				if (!r.proactive)
					RCBOT_DIAG("[RCBOT2] stall-escalate who=ammo-crate stage=2 reason=walk-stuck\n");
				return stop("walk-stuck", r.proactive ? 10.0f : 30.0f);
			}
			const bool placeHere = (!r.infantry && now - m_ammoCrate.progressAt > 6.0f && dist < 900.0f) ||
				(r.infantry && now - m_ammoCrate.progressAt > 4.0f && dist <= 260.0f);
			const bool idle = m_pSchedules == nullptr || m_pSchedules->isEmpty();
			if (now >= m_ammoCrate.nextNav && (idle || now >= m_ammoCrate.nextNav + 10.0f))
			{
				m_ammoCrate.nextNav = now + 3.0f;
				Vector away = origin - at;
				away.z = 0.0f;
				Vector spot = at + (away.Length() > 1.0f ? away.Normalized() : Vector(1, 0, 0)) * (r.infantry ? 70.0f : 250.0f);
				Vector onMesh;
				if (RCBotNavMesh::ClosestPointOnMesh(spot, 250.0f, onMesh))
					spot = onMesh;
				if (m_navGoal.active)
					endEmpiresNavmeshGoal("drop", "ammo-crate", 0.0f);
				cancelNavigationAttempt("ammo-crate");
				if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
					m_pSchedules->freeMemory();
				if (!requestNavigation(spot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
					setMoveTo(spot);
				RCBOT_DIAG("[RCBOT2] ammo-crate walk userid=%d veh=%d dist=%.0f\n", userId, m_ammoCrate.vehicle, dist);
			}
			if (!placeHere)
				return true;
			RCBOT_DIAG("[RCBOT2] ammo-crate stuck-place userid=%d veh=%d dist=%.0f\n", userId, m_ammoCrate.vehicle, dist);
		}
		enterStage2();
	}

	// Stationary stages (2..4): keep locomotion & sprint cleanly suppressed (matches EffectiveCapabilities).
	m_sprint.active = false;
	if (m_pButtons != nullptr)
		m_pButtons->letGo(IN_SPEED);
	m_iButtons &= ~IN_SPEED;
	stopMoving();
	m_fForwardSpeed = 0.0f;
	m_fSideSpeed = 0.0f;

	const char* kit = team == EMP_TEAM_NF ? "weapon_emp_nf_engineer_kit" : "weapon_emp_imp_engineer_kit";
	const edict_t* weapon = CClassInterface::getCurrentWeapon(m_pEdict);
	const bool kitActive = weapon != nullptr && !weapon->IsFree() && weapon->GetClassName() != nullptr &&
		std::strcmp(weapon->GetClassName(), kit) == 0;

	if (m_ammoCrate.stage == 2)
	{
		if (!kitActive)
		{
			selectWeaponName(kit);
			return true;
		}
		int item = -1;
		readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerBuildItem", item);
		if (item != 7)
		{
			if (now >= m_ammoCrate.nextNav && helpers != nullptr)
			{
				m_ammoCrate.nextNav = now + 0.5f;
				helpers->ClientCommand(m_pEdict, "engSelect 7\n");
			}
			return true;
		}
		// Aim at the ground just ahead, on the vehicle/player's side (the kit traces 100 from the eye).
		Vector dir = at - origin;
		dir.z = 0.0f;
		dir = dir.Length() > 1.0f ? dir.Normalized() : Vector(1, 0, 0);
		const float turn = 40.0f * static_cast<float>(m_ammoCrate.tries) * 3.14159265f / 180.0f;
		dir = Vector(dir.x * std::cos(turn) - dir.y * std::sin(turn), dir.x * std::sin(turn) + dir.y * std::cos(turn), 0.0f);
		const Vector eyeAt = getEyePosition();
		m_ammoCrate.target = Vector(eyeAt.x, eyeAt.y, origin.z) + dir * 80.0f;
		OwnCratesNear(team, origin, m_ammoCrate.before);
		m_ammoCrate.baseline = static_cast<int>(m_ammoCrate.before.size());
		m_ammoCrate.stage = 3;
		m_ammoCrate.stageAt = now;
		r.claimStage = 3;
	}

	if (m_ammoCrate.stage == 3)
	{
		setLookVector(m_ammoCrate.target);
		setLookAtTask(LOOK_VECTOR);
		if (now - m_ammoCrate.stageAt < 0.8f || !kitActive)
			return true;
		primaryAttack(true, 0.35f);
		m_ammoCrate.stage = 4;
		m_ammoCrate.stageAt = now;
		r.claimStage = 4;
		RCBOT_DIAG("[RCBOT2] ammo-crate place userid=%d veh=%d dist=%.0f try=%d\n", userId, m_ammoCrate.vehicle, dist,
			m_ammoCrate.tries);
		return true;
	}

	// stage == 4: a new crate near us is the success signal.
	setLookVector(m_ammoCrate.target);
	setLookAtTask(LOOK_VECTOR);
	if (NewOwnCrateNear(team, origin, m_ammoCrate.before))
	{
		RCBOT_DIAG("[RCBOT2] ammo-crate placed userid=%d veh=%d dist=%.0f infantry=%d proactive=%d\n",
			userId, m_ammoCrate.vehicle, dist, r.infantry ? 1 : 0, r.proactive ? 1 : 0);
		if (r.infantry)
			s_proactiveClaims[ClampTeamSlot(team)].MarkPlaced(r.driverUserId, at.x, at.y, at.z, userId, now);
		r = EmpiresAmmoRequest();
		m_ammoCrate.stage = 0;
		m_ammoCrate.vehicle = -1;
		m_ammoCrate.receiverUserId = -1;
		m_ammoCrate.move = false;
		m_ammoCrate.nextSearch = now + 5.0f;
		return false;
	}
	if (now - m_ammoCrate.stageAt < 2.0f)
		return true;
	{
		int item = -1;
		float nextSupply = -1.0f;
		readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerBuildItem", item);
		readEmpiresFloatProperty(m_pEdict, "m_flEngineerNextSupply", nextSupply);
		Vector forward;
		AngleVectors(m_vViewAngles, &forward);
		const Vector eye = getEyePosition();
		CTraceFilterSimpleLocal self(m_pEdict != nullptr ? m_pEdict->GetIServerEntity() : nullptr);
		CBotGlobals::traceLine(eye, eye + forward * 150.0f, MASK_SOLID, &self);
		std::vector<int> ownNow;
		OwnCratesNear(team, origin, ownNow);
		const trace_t* tr = CBotGlobals::getTraceResult();
		RCBOT_DIAG("[RCBOT2] ammo-crate miss userid=%d item=%d weapon=%s next_supply=%.1f now=%.1f view=(%.0f %.0f) "
			"target=(%.0f %.0f %.0f) eye=(%.0f %.0f %.0f) trace=%.2f end=(%.0f %.0f %.0f) crates=%d/%d all=%d\n", userId, item,
			weapon != nullptr && weapon->GetClassName() != nullptr ? weapon->GetClassName() : "-", nextSupply, now,
			m_vViewAngles.x, m_vViewAngles.y, m_ammoCrate.target.x, m_ammoCrate.target.y, m_ammoCrate.target.z, eye.x,
			eye.y, eye.z, tr != nullptr ? tr->fraction : -1.0f, tr != nullptr ? tr->endpos.x : 0.0f,
			tr != nullptr ? tr->endpos.y : 0.0f, tr != nullptr ? tr->endpos.z : 0.0f, static_cast<int>(ownNow.size()),
			m_ammoCrate.baseline, CratesNear(origin, 1.0e9f));
	}
	if (++m_ammoCrate.tries >= kMaxTries)
		return stop("no-crate", r.proactive ? 15.0f : 30.0f);
	// Next try from a new spot beside the vehicle/player, each time on another side.
	Vector side = origin - at;
	side.z = 0.0f;
	side = side.Length() > 1.0f ? side.Normalized() : Vector(1, 0, 0);
	const float turn = 120.0f * 3.14159265f / 180.0f;
	side = Vector(side.x * std::cos(turn) - side.y * std::sin(turn), side.x * std::sin(turn) + side.y * std::cos(turn), 0.0f);
	ICollideable* hull = vehicle->GetCollideable();
	const float reach = (hull != nullptr ? (std::max)(hull->OBBMaxs().Length2D(), hull->OBBMins().Length2D()) : 150.0f) + 70.0f;
	m_ammoCrate.stand = at + side * reach;
	Vector onMesh;
	if (RCBotNavMesh::ClosestPointOnMesh(m_ammoCrate.stand, 150.0f, onMesh))
		m_ammoCrate.stand = onMesh;
	m_ammoCrate.move = true;
	m_ammoCrate.stage = 1;
	m_ammoCrate.stageAt = now;
	m_ammoCrate.nextNav = 0.0f;
	r.claimStage = 1;
	return true;
}
