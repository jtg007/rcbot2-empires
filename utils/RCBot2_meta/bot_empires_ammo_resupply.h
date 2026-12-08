// Pure SDK-free contract for Empires engineer ammo resupply:
// 1. Human ammo call routing (emp_menu_command 29 / 14 & chat): selects the nearest eligible
//    friendly engineer on foot within a sensible radius and supports closer-engineer handoff.
// 2. Proactive pass-by ammo crate drops for nearby low-ammo teammates (humans & bots on foot),
//    strictly guarded against combat/cover/higher duties, existing friendly crates or built
//    armories, and duplicate drops via a central per-team receiver/spot claim & cooldown table.
#ifndef BOT_EMPIRES_AMMO_RESUPPLY_H
#define BOT_EMPIRES_AMMO_RESUPPLY_H

#include <cmath>

namespace EmpiresAmmoResupply
{
// Empires GetAmmoDef() ammo type indices (verified in server_srv.so 0x397260 & scripts_000.vpk).
constexpr int kAmmoMelee = 1;
constexpr int kAmmoGrenade = 2;
constexpr int kAmmoRockets = 3;
constexpr int kAmmoPistol = 4;
constexpr int kAmmoSmg = 5;
constexpr int kAmmoRifle = 6;
constexpr int kAmmo50Cal = 7;
constexpr int kAmmoHmg = 8;
constexpr int kAmmoMortar = 9;
constexpr int kAmmoMissile = 10;
constexpr int kAmmoEngineerResources = 11;
constexpr int kAmmoSmokeGrenade = 12;
constexpr int kAmmoIncedGrenade = 13;
constexpr int kAmmoSeismicGrenade = 14;
constexpr int kAmmoMineGrenade = 15;
constexpr int kAmmoBuckshot = 16;
constexpr int kAmmoStickyGrenade = 17;
constexpr int kAmmoPistol2 = 18;
constexpr int kAmmoSmg2 = 19;
constexpr int kAmmoShotgunBuckshot = 20;
constexpr int kAmmoMachinePistol = 21;
constexpr int kAmmoVehicleMg = 22;

// Empires infantry class IDs.
constexpr int kClassScout = 0;
constexpr int kClassRifleman = 1;
constexpr int kClassGrenadier = 2;
constexpr int kClassEngineer = 3;

// Human & vehicle explicit call radii / lifetimes.
constexpr float kHumanInfantryCallRange = 3600.0f;
constexpr float kVehicleCallSearchRange = 16000.0f;
constexpr float kHumanInfantryCallBaseDuration = 45.0f;
constexpr float kHumanInfantryCallMaxDuration = 95.0f;
constexpr float kHumanInfantryCallClaimGrace = 12.0f;
constexpr float kHumanInfantryPreferredGrace = 2.5f;
constexpr float kCloserEngineerTakeoverMargin = 450.0f;
constexpr float kCloserEngineerTakeoverRatio = 0.72f;
constexpr float kExplicitHumanCrateSkipRadius = 220.0f;

// Proactive pass-by ammo drop radii / timings.
constexpr float kProactiveDropRange = 550.0f;
constexpr float kProactiveMaxHeightDiff = 140.0f;
constexpr float kProactiveAbortRange = 760.0f;
constexpr float kExistingSourceRadius = 380.0f;
constexpr float kExistingSourceHeight = 140.0f;
constexpr float kProactiveClaimDuration = 12.0f;
constexpr float kProactiveReceiverCooldown = 35.0f;
constexpr float kProactiveSpotDedupRadius = 380.0f;
constexpr float kInfantryPlaceRange = 140.0f;
constexpr float kProactivePlaceRange = 160.0f;

// Reserve thresholds.
constexpr int kHeavySpecialLowThreshold = 4;      // <= 4 of 12 RPG rockets / mortar shells
constexpr int kPrimaryLowPercent = 35;            // <= 35% of class max reserve
constexpr int kSidearmOnlyLowPercent = 30;        // <= 30% when no primary firearm carried
constexpr int kUtilityPlusPrimaryPercent = 60;    // empty grenades/mines only if primary <= 60%

enum class AmmoNeedReason
{
	NONE = 0,
	LOW_SPECIAL_HEAVY,
	LOW_PRIMARY_RESERVE,
	LOW_UTILITY_AND_PRIMARY,
	LOW_SIDEARM_ONLY
};

inline const char* AmmoNeedReasonName(AmmoNeedReason r)
{
	switch (r)
	{
	case AmmoNeedReason::LOW_SPECIAL_HEAVY:       return "low-special-heavy";
	case AmmoNeedReason::LOW_PRIMARY_RESERVE:     return "low-primary";
	case AmmoNeedReason::LOW_UTILITY_AND_PRIMARY: return "low-utility-primary";
	case AmmoNeedReason::LOW_SIDEARM_ONLY:        return "low-sidearm";
	case AmmoNeedReason::NONE:
	default:                                      return "none";
	}
}

inline bool IsHeavySpecialAmmo(int ammoType)
{
	return ammoType == kAmmoRockets || ammoType == kAmmoMortar || ammoType == kAmmoMissile;
}

inline bool IsPrimaryFirearmAmmo(int ammoType)
{
	return ammoType == kAmmoSmg || ammoType == kAmmoRifle || ammoType == kAmmo50Cal ||
		ammoType == kAmmoHmg || ammoType == kAmmoSmg2 || ammoType == kAmmoShotgunBuckshot;
}

inline bool IsSidearmAmmo(int ammoType)
{
	return ammoType == kAmmoPistol || ammoType == kAmmoPistol2 ||
		ammoType == kAmmoBuckshot || ammoType == kAmmoMachinePistol;
}

inline bool IsUtilityExplosiveAmmo(int ammoType)
{
	return ammoType == kAmmoGrenade || ammoType == kAmmoSeismicGrenade ||
		ammoType == kAmmoMineGrenade || ammoType == kAmmoStickyGrenade;
}

// Per-class max reserve ammo verified from Empires scripts_000.vpk.
inline int MaxReserveForClassAmmo(int classId, int ammoType)
{
	switch (classId)
	{
	case kClassScout:
		switch (ammoType)
		{
		case kAmmoRifle:           return 20;
		case kAmmoShotgunBuckshot: return 24;
		case kAmmoSmg2:            return 160;
		case kAmmo50Cal:           return 56;
		case kAmmoBuckshot:        return 10;
		case kAmmoMachinePistol:   return 60;
		case kAmmoPistol:          return 48;
		case kAmmoPistol2:         return 28;
		case kAmmoGrenade:         return 6;
		case kAmmoStickyGrenade:   return 2;
		default:                   break;
		}
		break;
	case kClassRifleman:
		switch (ammoType)
		{
		case kAmmo50Cal:           return 40;
		case kAmmoHmg:             return 250;
		case kAmmoRifle:           return 150;
		case kAmmoSmg:             return 150;
		case kAmmoSmg2:            return 160;
		case kAmmoBuckshot:        return 10;
		case kAmmoMachinePistol:   return 60;
		case kAmmoPistol:          return 48;
		case kAmmoPistol2:         return 28;
		case kAmmoGrenade:         return 3;
		case kAmmoSeismicGrenade:  return 4;
		case kAmmoStickyGrenade:   return 2;
		default:                   break;
		}
		break;
	case kClassGrenadier:
		switch (ammoType)
		{
		case kAmmoRockets:         return 12;
		case kAmmoMortar:          return 12;
		case kAmmoBuckshot:        return 14;
		case kAmmoMachinePistol:   return 75;
		case kAmmoPistol:          return 60;
		case kAmmoPistol2:         return 35;
		case kAmmoGrenade:         return 5;
		case kAmmoMineGrenade:     return 5;
		default:                   break;
		}
		break;
	case kClassEngineer:
		switch (ammoType)
		{
		case kAmmoShotgunBuckshot: return 18;
		case kAmmoSmg:             return 105;
		case kAmmoSmg2:            return 120;
		case kAmmo50Cal:           return 42;
		case kAmmoBuckshot:        return 8;
		case kAmmoMachinePistol:   return 45;
		case kAmmoPistol:          return 36;
		case kAmmoPistol2:         return 21;
		case kAmmoSeismicGrenade:  return 5;
		default:                   break;
		}
		break;
	default:
		break;
	}
	// Conservative fallback when class is unknown (avoid false positives on Scout 20-round sniper).
	switch (ammoType)
	{
	case kAmmoRockets:
	case kAmmoMortar:
	case kAmmoMissile:         return 12;
	case kAmmoHmg:             return 250;
	case kAmmoSmg2:            return 120;
	case kAmmoSmg:             return 105;
	case kAmmo50Cal:           return 40;
	case kAmmoRifle:           return 20;
	case kAmmoShotgunBuckshot: return 18;
	case kAmmoMachinePistol:   return 45;
	case kAmmoPistol:          return 36;
	case kAmmoPistol2:         return 21;
	case kAmmoBuckshot:        return 8;
	case kAmmoGrenade:         return 3;
	case kAmmoSeismicGrenade:  return 4;
	case kAmmoMineGrenade:     return 5;
	case kAmmoStickyGrenade:   return 2;
	default:                   return 0;
	}
}

struct WeaponAmmoSample
{
	int ammoType = -1;
	int reserve = -1;
};

struct AmmoNeedAssessment
{
	bool needsAmmo = false;
	AmmoNeedReason reason = AmmoNeedReason::NONE;
	float minRatio = 1.0f;
	int urgency = 0;
	int triggerAmmoType = -1;
	int triggerReserve = -1;
};

inline AmmoNeedAssessment AssessTeammateAmmoNeed(int classId, const WeaponAmmoSample* samples, int sampleCount)
{
	AmmoNeedAssessment out;
	if (samples == nullptr || sampleCount <= 0)
		return out;

	bool hasPrimaryOrHeavy = false;
	float worstPrimaryRatio = 1.0f;
	int worstPrimaryType = -1;
	int worstPrimaryReserve = -1;

	bool hasHeavyLow = false;
	int worstHeavyReserve = 9999;
	int worstHeavyType = -1;
	float worstHeavyRatio = 1.0f;

	bool hasUtilityEmpty = false;
	int emptyUtilityType = -1;

	bool hasSidearmLow = false;
	float worstSidearmRatio = 1.0f;
	int worstSidearmType = -1;
	int worstSidearmReserve = -1;

	for (int i = 0; i < sampleCount; ++i)
	{
		const int type = samples[i].ammoType;
		const int res = samples[i].reserve;
		if (type <= 0 || res < 0 || type == kAmmoMelee || type == kAmmoEngineerResources ||
			type == kAmmoVehicleMg || type == kAmmoSmokeGrenade || type == kAmmoIncedGrenade)
			continue;

		const int maxRes = MaxReserveForClassAmmo(classId, type);
		if (maxRes <= 0)
			continue;

		const float ratio = static_cast<float>(res) / static_cast<float>(maxRes);

		if (IsHeavySpecialAmmo(type))
		{
			hasPrimaryOrHeavy = true;
			if (ratio < worstPrimaryRatio)
			{
				worstPrimaryRatio = ratio;
				worstPrimaryType = type;
				worstPrimaryReserve = res;
			}
			if (res <= kHeavySpecialLowThreshold)
			{
				if (!hasHeavyLow || res < worstHeavyReserve)
				{
					hasHeavyLow = true;
					worstHeavyReserve = res;
					worstHeavyType = type;
					worstHeavyRatio = ratio;
				}
			}
		}
		else if (IsPrimaryFirearmAmmo(type))
		{
			hasPrimaryOrHeavy = true;
			if (ratio < worstPrimaryRatio)
			{
				worstPrimaryRatio = ratio;
				worstPrimaryType = type;
				worstPrimaryReserve = res;
			}
		}
		else if (IsUtilityExplosiveAmmo(type))
		{
			if (res == 0 && !hasUtilityEmpty)
			{
				hasUtilityEmpty = true;
				emptyUtilityType = type;
			}
		}
		else if (IsSidearmAmmo(type))
		{
			if (res * 100 <= maxRes * kSidearmOnlyLowPercent)
			{
				if (!hasSidearmLow || ratio < worstSidearmRatio)
				{
					hasSidearmLow = true;
					worstSidearmRatio = ratio;
					worstSidearmType = type;
					worstSidearmReserve = res;
				}
			}
		}
	}

	if (hasHeavyLow)
	{
		out.needsAmmo = true;
		out.reason = AmmoNeedReason::LOW_SPECIAL_HEAVY;
		out.minRatio = worstHeavyRatio;
		out.urgency = (worstHeavyReserve == 0) ? 350 : (300 - worstHeavyReserve * 25);
		out.triggerAmmoType = worstHeavyType;
		out.triggerReserve = worstHeavyReserve;
		return out;
	}

	if (worstPrimaryType >= 0)
	{
		const int maxRes = MaxReserveForClassAmmo(classId, worstPrimaryType);
		if (maxRes > 0 && worstPrimaryReserve * 100 <= maxRes * kPrimaryLowPercent)
		{
			out.needsAmmo = true;
			out.reason = AmmoNeedReason::LOW_PRIMARY_RESERVE;
			out.minRatio = worstPrimaryRatio;
			out.urgency = 220 - static_cast<int>(worstPrimaryRatio * 100.0f);
			if (worstPrimaryReserve == 0)
				out.urgency += 60;
			out.triggerAmmoType = worstPrimaryType;
			out.triggerReserve = worstPrimaryReserve;
			return out;
		}
		if (hasUtilityEmpty && maxRes > 0 && worstPrimaryReserve * 100 <= maxRes * kUtilityPlusPrimaryPercent)
		{
			out.needsAmmo = true;
			out.reason = AmmoNeedReason::LOW_UTILITY_AND_PRIMARY;
			out.minRatio = worstPrimaryRatio;
			out.urgency = 140 - static_cast<int>(worstPrimaryRatio * 50.0f);
			out.triggerAmmoType = emptyUtilityType;
			out.triggerReserve = 0;
			return out;
		}
	}

	if (!hasPrimaryOrHeavy && hasSidearmLow)
	{
		out.needsAmmo = true;
		out.reason = AmmoNeedReason::LOW_SIDEARM_ONLY;
		out.minRatio = worstSidearmRatio;
		out.urgency = 150 - static_cast<int>(worstSidearmRatio * 100.0f);
		out.triggerAmmoType = worstSidearmType;
		out.triggerReserve = worstSidearmReserve;
		return out;
	}

	return out;
}

struct EngineerCallCandidate
{
	int userId = -1;
	float dist2D = 1.0e9f;
	bool eligible = false;
	bool onSupplyCooldown = false;
	bool engibotOutOfLeash = false;
};

// Selects the nearest eligible friendly engineer on foot within maxRange for a human ammo call.
inline int SelectNearestEngineerForCall(const EngineerCallCandidate* candidates, int count,
	float maxRange = kHumanInfantryCallRange)
{
	if (candidates == nullptr || count <= 0 || maxRange <= 0.0f)
		return -1;
	int bestUid = -1;
	float bestDist = maxRange + 1.0f;
	for (int i = 0; i < count; ++i)
	{
		const EngineerCallCandidate& c = candidates[i];
		if (c.userId <= 0 || !c.eligible || c.onSupplyCooldown || c.engibotOutOfLeash || c.dist2D > maxRange)
			continue;
		if (bestUid < 0 || c.dist2D < bestDist - 1.0f ||
			(std::fabs(c.dist2D - bestDist) <= 1.0f && c.userId < bestUid))
		{
			bestUid = c.userId;
			bestDist = c.dist2D;
		}
	}
	return bestUid;
}

// Allows a strictly closer engineer to take over a walking (stage <= 1) ammo-call claim so a far
// engineer who ticked first cannot hold a human caller hostage from across the map.
inline bool ShouldCloserEngineerTakeOver(float candidateDist, float currentHolderDist, int currentHolderStage)
{
	if (currentHolderStage > 1 || candidateDist < 0.0f || currentHolderDist <= 0.0f)
		return false;
	return candidateDist < currentHolderDist * kCloserEngineerTakeoverRatio &&
		(currentHolderDist - candidateDist) >= kCloserEngineerTakeoverMargin;
}

// Guard snapshot for whether a friendly on-foot engineer may proactively drop an ammo crate.
struct ProactiveEngineerGuardInput
{
	bool alive = false;
	bool isEngineer = false;
	bool inVehicle = false;
	bool vehicleOwnsBot = false;
	bool supplyOnCooldown = false;
	bool enemyInSight = false;
	bool combatEngaged = false;
	int skirmishPhase = 0;
	bool buildAssignCoverSprint = false;
	bool coverScheduleActive = false;
	bool shakenActive = false;
	bool commanderDutyBlocked = false;
	bool hasHumanCommanderOrder = false;
	bool commanderMoveActive = false;
	bool squadSpatialMoveActive = false;
	bool higherEngineerDutyActive = false;
};

inline bool CanEngineerDropProactively(const ProactiveEngineerGuardInput& in, const char** outReason = nullptr)
{
	auto reject = [&](const char* why) {
		if (outReason != nullptr)
			*outReason = why;
		return false;
	};
	if (!in.alive || !in.isEngineer)
		return reject("not-engineer");
	if (in.inVehicle || in.vehicleOwnsBot)
		return reject("vehicle");
	if (in.supplyOnCooldown)
		return reject("supply-cooldown");
	if (in.enemyInSight)
		return reject("enemy-in-sight");
	if (in.combatEngaged || in.skirmishPhase != 0)
		return reject("skirmish-combat");
	if (in.buildAssignCoverSprint)
		return reject("cover-sprint");
	if (in.coverScheduleActive || in.shakenActive)
		return reject("cover");
	if (in.commanderDutyBlocked)
		return reject("commander-duty");
	if (in.hasHumanCommanderOrder)
		return reject("human-order");
	if (in.commanderMoveActive)
		return reject("commander-move");
	if (in.squadSpatialMoveActive)
		return reject("squad-spatial");
	if (in.higherEngineerDutyActive)
		return reject("higher-duty");
	if (outReason != nullptr)
		*outReason = "ok";
	return true;
}

inline bool ShouldAbortActiveProactiveDrop(bool enemyInSight, bool combatEngaged, bool coverScheduleActive,
	float dist2D, bool hasNearbyFriendlyCrate, bool hasNearbyFriendlyArmory, int stage,
	const char** outReason = nullptr)
{
	auto abortWith = [&](const char* why) {
		if (outReason != nullptr)
			*outReason = why;
		return true;
	};
	if (enemyInSight)
		return abortWith("proactive-enemy");
	if (coverScheduleActive)
		return abortWith("proactive-cover");
	if (stage <= 2)
	{
		if (combatEngaged)
			return abortWith("proactive-combat");
		if (hasNearbyFriendlyCrate)
			return abortWith("proactive-crate-exists");
		if (hasNearbyFriendlyArmory)
			return abortWith("proactive-armory-exists");
		if (dist2D > kProactiveAbortRange)
			return abortWith("proactive-far");
	}
	return false;
}

// Central per-team claim & post-drop cooldown registry preventing duplicate crates for the same
// receiver or spot when multiple friendly engineers pass nearby simultaneously.
struct ReceiverClaimSlot
{
	int receiverUserId = -1;
	int engineerUserId = -1;
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	float claimUntil = 0.0f;
	float cooldownUntil = 0.0f;
};

class ReceiverClaimTable
{
public:
	static constexpr int kMaxSlots = 16;

	void Reset()
	{
		for (int i = 0; i < kMaxSlots; ++i)
			m_slots[i] = ReceiverClaimSlot();
	}

	bool IsBlockedForEngineer(int receiverUserId, float rx, float ry, float rz,
		int engineerUserId, float now) const
	{
		for (int i = 0; i < kMaxSlots; ++i)
		{
			const ReceiverClaimSlot& s = m_slots[i];
			if (s.receiverUserId <= 0)
				continue;
			const bool activeClaim = s.claimUntil > 0.0f && now <= s.claimUntil && (s.claimUntil - now) <= 120.0f;
			const bool activeCooldown = s.cooldownUntil > 0.0f && now <= s.cooldownUntil && (s.cooldownUntil - now) <= 180.0f;
			if (!activeClaim && !activeCooldown)
				continue;

			const bool sameReceiver = (receiverUserId > 0 && s.receiverUserId == receiverUserId);
			const float dx = rx - s.x;
			const float dy = ry - s.y;
			const float dz = std::fabs(rz - s.z);
			const bool sameSpot = (dx * dx + dy * dy <= kProactiveSpotDedupRadius * kProactiveSpotDedupRadius) &&
				(dz <= kExistingSourceHeight);
			if (!sameReceiver && !sameSpot)
				continue;

			if (activeCooldown)
				return true;
			if (activeClaim && s.engineerUserId > 0 && s.engineerUserId != engineerUserId)
				return true;
		}
		return false;
	}

	bool TryClaim(int receiverUserId, float rx, float ry, float rz,
		int engineerUserId, float now, float duration = kProactiveClaimDuration)
	{
		if (receiverUserId <= 0 || engineerUserId <= 0 || duration <= 0.0f)
			return false;
		if (IsBlockedForEngineer(receiverUserId, rx, ry, rz, engineerUserId, now))
			return false;

		int targetIdx = -1;
		int freeIdx = -1;
		int oldestIdx = 0;
		float oldestEnd = 1.0e30f;

		for (int i = 0; i < kMaxSlots; ++i)
		{
			const ReceiverClaimSlot& s = m_slots[i];
			if (s.receiverUserId == receiverUserId)
			{
				targetIdx = i;
				break;
			}
			const float endAt = (s.claimUntil > s.cooldownUntil) ? s.claimUntil : s.cooldownUntil;
			const bool expired = (s.receiverUserId <= 0) || (now > endAt) || ((endAt - now) > 180.0f);
			if (expired && freeIdx < 0)
				freeIdx = i;
			if (endAt < oldestEnd)
			{
				oldestEnd = endAt;
				oldestIdx = i;
			}
		}

		const int idx = (targetIdx >= 0) ? targetIdx : (freeIdx >= 0 ? freeIdx : oldestIdx);
		ReceiverClaimSlot& slot = m_slots[idx];
		slot.receiverUserId = receiverUserId;
		slot.engineerUserId = engineerUserId;
		slot.x = rx;
		slot.y = ry;
		slot.z = rz;
		slot.claimUntil = now + duration;
		if (slot.cooldownUntil < now || (slot.cooldownUntil - now) > 180.0f)
			slot.cooldownUntil = 0.0f;
		return true;
	}

	void RenewClaim(int receiverUserId, float rx, float ry, float rz,
		int engineerUserId, float now, float extend = 3.0f)
	{
		if (receiverUserId <= 0 || engineerUserId <= 0)
			return;
		for (int i = 0; i < kMaxSlots; ++i)
		{
			ReceiverClaimSlot& s = m_slots[i];
			if (s.receiverUserId == receiverUserId && s.engineerUserId == engineerUserId)
			{
				s.x = rx;
				s.y = ry;
				s.z = rz;
				s.claimUntil = now + extend;
				return;
			}
		}
	}

	void ReleaseClaim(int receiverUserId, int engineerUserId)
	{
		if (receiverUserId <= 0 || engineerUserId <= 0)
			return;
		for (int i = 0; i < kMaxSlots; ++i)
		{
			ReceiverClaimSlot& s = m_slots[i];
			if (s.receiverUserId == receiverUserId && s.engineerUserId == engineerUserId)
			{
				s.engineerUserId = -1;
				s.claimUntil = 0.0f;
				return;
			}
		}
	}

	void MarkPlaced(int receiverUserId, float rx, float ry, float rz,
		int engineerUserId, float now, float cooldown = kProactiveReceiverCooldown)
	{
		if (receiverUserId <= 0 || cooldown <= 0.0f)
			return;
		int idx = -1;
		int freeIdx = -1;
		int oldestIdx = 0;
		float oldestEnd = 1.0e30f;
		for (int i = 0; i < kMaxSlots; ++i)
		{
			const ReceiverClaimSlot& s = m_slots[i];
			if (s.receiverUserId == receiverUserId)
			{
				idx = i;
				break;
			}
			const float endAt = (s.claimUntil > s.cooldownUntil) ? s.claimUntil : s.cooldownUntil;
			const bool expired = (s.receiverUserId <= 0) || (now > endAt) || ((endAt - now) > 180.0f);
			if (expired && freeIdx < 0)
				freeIdx = i;
			if (endAt < oldestEnd)
			{
				oldestEnd = endAt;
				oldestIdx = i;
			}
		}
		if (idx < 0)
			idx = (freeIdx >= 0) ? freeIdx : oldestIdx;
		ReceiverClaimSlot& slot = m_slots[idx];
		slot.receiverUserId = receiverUserId;
		slot.engineerUserId = engineerUserId;
		slot.x = rx;
		slot.y = ry;
		slot.z = rz;
		slot.claimUntil = 0.0f;
		slot.cooldownUntil = now + cooldown;
	}

private:
	ReceiverClaimSlot m_slots[kMaxSlots];
};

struct ProactiveReceiverCandidate
{
	int receiverEntIndex = -1;
	int receiverUserId = -1;
	bool isHuman = false;
	float dist2D = 1.0e9f;
	float absDz = 0.0f;
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	AmmoNeedAssessment need;
	bool hasNearbyFriendlyCrate = false;
	bool hasNearbyFriendlyArmory = false;
	bool engibotOutOfLeash = false;
	float squadDoctrineBonus = 0.0f; // Etappe C3: soft same-squad bonus for SQUAD_MEDIC_PIONEER (strictly < human +200)
};

inline int SelectBestProactiveReceiver(const ProactiveEngineerGuardInput& eng,
	const ProactiveReceiverCandidate* candidates, int count,
	const ReceiverClaimTable& claims, int engineerUserId, float now,
	const char** outRejectReason = nullptr)
{
	if (!CanEngineerDropProactively(eng, outRejectReason))
		return -1;
	if (candidates == nullptr || count <= 0)
	{
		if (outRejectReason != nullptr)
			*outRejectReason = "no-candidates";
		return -1;
	}

	int bestIdx = -1;
	float bestScore = -1.0e9f;
	const char* lastSkip = "none-low";

	for (int i = 0; i < count; ++i)
	{
		const ProactiveReceiverCandidate& c = candidates[i];
		if (c.receiverEntIndex <= 0 || c.receiverUserId <= 0 || c.engibotOutOfLeash)
			continue;
		if (c.dist2D > kProactiveDropRange || c.absDz > kProactiveMaxHeightDiff)
			continue;
		if (!c.need.needsAmmo)
			continue;
		if (c.hasNearbyFriendlyCrate)
		{
			lastSkip = "existing-crate";
			continue;
		}
		if (c.hasNearbyFriendlyArmory)
		{
			lastSkip = "existing-armory";
			continue;
		}
		if (claims.IsBlockedForEngineer(c.receiverUserId, c.x, c.y, c.z, engineerUserId, now))
		{
			lastSkip = "claimed-or-cooldown";
			continue;
		}

		const float score = (c.isHuman ? 200.0f : 0.0f) + c.squadDoctrineBonus +
			static_cast<float>(c.need.urgency) - c.dist2D * 0.25f;
		if (bestIdx < 0 || score > bestScore + 0.01f ||
			(std::fabs(score - bestScore) <= 0.01f && c.receiverUserId < candidates[bestIdx].receiverUserId))
		{
			bestIdx = i;
			bestScore = score;
		}
	}

	if (bestIdx < 0 && outRejectReason != nullptr)
		*outRejectReason = lastSkip;
	else if (bestIdx >= 0 && outRejectReason != nullptr)
		*outRejectReason = "ok";
	return bestIdx;
}

} // namespace EmpiresAmmoResupply

#endif // BOT_EMPIRES_AMMO_RESUPPLY_H
