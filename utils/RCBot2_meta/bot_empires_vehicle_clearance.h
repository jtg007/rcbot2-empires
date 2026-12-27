#ifndef __BOT_EMPIRES_VEHICLE_CLEARANCE_H__
#define __BOT_EMPIRES_VEHICLE_CLEARANCE_H__

#include <algorithm>
#include <cmath>
#include <cstdint>

// SDK-free chassis-specific vehicle turret/roof height & overhang clearance contract.
//
// Ground truth verified from models_legacy_dir.vpk (.mdl hull/turret/cannon bounds,
// turret mount attachment Z, VPhysics .phy collision solids) cross-checked against live
// origin.z - floor.z measurements on emp_streetsoffire and gate arch clearances on
// emp_crossroads (East & West Gates: floorZ=-224, archZ=+32 -> 256 HU vertical clearance).
//
// Notes on visual antennas vs. VPhysics collision solids:
// - BE Heavy turret .mdl bbox reaches +185.4 HU due to the thin whip antenna, while
//   the solid VPhysics turret collision hull tops out near +68..93 HU above mountZ=83.4
//   (total physical height ~184 HU above road).
// - NF CV hull .mdl bbox reaches +207.4 HU above origin (+78 HU above road = 285 HU)
//   due to its non-solid mast, while its VPhysics solid roof tops out at +139.5 HU above
//   origin (total physical height ~218 HU above road), clearing 256 HU Crossroads gates.

namespace EmpiresVehicleClearance
{

constexpr float kDefaultSafetyPad = 12.0f;    // suspension travel / pitch on uneven roads
constexpr float kMaxCeilingProbeHeight = 320.0f; // open sky / high ceiling sentinel
constexpr float kRoofRayInsetBelowTop = 6.0f; // horizontal turret-top probe inside roof envelope
constexpr float kLowClearanceBlockMargin = 8.0f; // height-scoped edge block threshold slack

// Reference real-map clearances verified directly from BSP geometry:
constexpr float kCrossroadsGateClearance = 256.0f;          // emp_crossroads BE East/West gates
constexpr float kStreetsoffireOverpassLow = 144.0f;         // emp_streetsoffire concrete underpasses (128-196 HU)
constexpr float kStreetsoffireUnderpassMid = 192.0f;        // emp_streetsoffire mid concrete overpasses
constexpr float kStreetsoffireNfExitOverhang = 212.0f;      // emp_streetsoffire NF exit sloped concrete overhang (b#5428..5430)

struct ChassisHeightSpec
{
	int chassis;
	const char* name;
	float originAboveGround;       // typical standing origin.z - floor.z
	float physicalTopAboveGround;  // VPhysics hull + turret top above ground surface
	float safetyPad;               // bump / pitch margin

	constexpr float RequiredClearanceAboveGround() const
	{
		return physicalTopAboveGround + safetyPad;
	}

	// Upper Z bound relative to vehicle origin when groundZ is unknown.
	constexpr float TopOffsetFromOrigin() const
	{
		return RequiredClearanceAboveGround() - originAboveGround;
	}

	// Horizontal ray-trace Z offset relative to vehicle origin to sample turret/roof top.
	constexpr float RoofRayOffsetFromOrigin() const
	{
		return TopOffsetFromOrigin() - kRoofRayInsetBelowTop;
	}
};

inline constexpr ChassisHeightSpec SpecForChassis(const int chassis)
{
	switch (chassis)
	{
	// Northern Faction
	case 0:  return { 0,  "nf_jeep",      28.0f,  82.0f, kDefaultSafetyPad }; // req 94 HU
	case 1:  return { 1,  "nf_apc",       42.0f, 179.0f, kDefaultSafetyPad }; // req 191 HU
	case 2:  return { 2,  "nf_light",     45.0f, 152.0f, kDefaultSafetyPad }; // req 164 HU
	case 3:  return { 3,  "nf_medium",     4.0f, 212.0f, kDefaultSafetyPad }; // req 224 HU
	case 4:  return { 4,  "nf_artillery",  4.0f, 142.0f, kDefaultSafetyPad }; // req 154 HU
	case 5:  return { 5,  "nf_heavy",     -7.0f, 206.0f, kDefaultSafetyPad }; // req 218 HU
	case 16: return { 16, "nf_cv",        78.0f, 218.0f, kDefaultSafetyPad }; // req 230 HU
	// Brenodi Empire
	case 8:  return { 8,  "be_jeep",       4.0f,  71.0f, kDefaultSafetyPad }; // req 83 HU
	case 9:  return { 9,  "be_apc",       39.0f, 195.0f, kDefaultSafetyPad }; // req 207 HU
	case 10: return { 10, "be_afv",       39.0f, 195.0f, kDefaultSafetyPad }; // req 207 HU
	case 11: return { 11, "be_medium",    10.0f, 180.0f, kDefaultSafetyPad }; // req 192 HU
	case 12: return { 12, "be_artillery",  4.0f, 125.0f, kDefaultSafetyPad }; // req 137 HU
	case 13: return { 13, "be_heavy",      4.0f, 184.0f, kDefaultSafetyPad }; // req 196 HU
	case 15: return { 15, "be_cv",         4.0f, 194.0f, kDefaultSafetyPad }; // req 206 HU
	default: return { -1, "unknown",      16.0f, 180.0f, kDefaultSafetyPad }; // req 192 HU
	}
}

inline float RequiredClearanceForChassis(const int chassis)
{
	return SpecForChassis(chassis).RequiredClearanceAboveGround();
}

// Compute turret/roof horizontal trace Z offset relative to vehicle origin, guaranteed to sit
// meaningfully above the lower hull trace slice (`hullLift`).
inline float RoofTraceLiftFromOrigin(const int chassis, const float hullLift)
{
	const float roofOffset = SpecForChassis(chassis).RoofRayOffsetFromOrigin();
	return (std::max)(hullLift + 24.0f, roofOffset);
}

// Compute 3D hull-sweep upper Z bound relative to vehicle origin when live floor height is known.
// `groundDeltaZ` is `floorZ - origin.z`. Never smaller than the hull entity's own `obbMaxZ`.
inline float HullSweepTopFromOrigin(const int chassis, const float groundDeltaZ,
	const float obbMaxZ, const float boxBottom)
{
	const float reqTop = groundDeltaZ + RequiredClearanceForChassis(chassis);
	return (std::max)(boxBottom + 1.0f, (std::max)(obbMaxZ, reqTop));
}

inline bool CeilingClearForHeight(const float ceilingAboveGround, const float requiredHeight)
{
	if (requiredHeight <= 0.0f)
		return true;
	return ceilingAboveGround >= requiredHeight;
}

inline bool CeilingClearForChassis(const float ceilingAboveGround, const int chassis)
{
	return CeilingClearForHeight(ceilingAboveGround, RequiredClearanceForChassis(chassis));
}

// NavMesh A* edge transition rule:
// - Entering an area whose ceiling is below `requiredHeight` is blocked when coming from
//   open/higher clearance OR when continuing flat/deeper under a low overhang.
// - Leaving a low-clearance area back toward a higher/clear area remains allowed so a
//   vehicle that spawned or got pushed under an overhang can still route out to open sky.
inline bool NavEdgeBlockedByCeiling(const float fromCeiling, const float toCeiling,
	const float requiredHeight)
{
	if (requiredHeight <= 0.0f)
		return false;
	if (toCeiling >= requiredHeight)
		return false;
	return fromCeiling >= requiredHeight || toCeiling <= fromCeiling + 4.0f;
}

// Combine lower hull ray fraction and upper turret/roof ray fraction conservatively.
inline float CombineHullAndRoofFraction(const float hullFrac, const float roofFrac)
{
	return (std::min)(hullFrac, roofFrac);
}

// True when the lower hull path looks open, yet an overhead structure hits the turret/roof slice.
inline bool IsLowClearanceHit(const float hullFrac, const float roofFrac)
{
	return roofFrac < 0.99f && roofFrac < hullFrac - 0.05f;
}

// Height threshold recorded on a runtime height-scoped NavMesh edge block when a vehicle
// detects a local low-clearance overhang (allows shorter chassis like Jeeps to keep passing).
inline float LowClearanceBlockMinHeight(const float vehicleRequiredHeight)
{
	if (vehicleRequiredHeight <= 0.0f)
		return 0.0f;
	return (std::max)(80.0f, vehicleRequiredHeight - kLowClearanceBlockMargin);
}

// True when a NavMesh vehicle edge block applies to a vehicle needing `vehicleRequiredHeight`.
// `blockMinHeight <= 0` is a general (non-height) obstacle block affecting all vehicles.
// `blockMinHeight > 0` is a height-scoped low-clearance block that only blocks vehicles
// with `vehicleRequiredHeight >= blockMinHeight` (or unknown height <= 0).
inline bool EdgeBlockAppliesToHeight(const float blockMinHeight, const float vehicleRequiredHeight)
{
	if (blockMinHeight <= 0.0f)
		return true;
	if (vehicleRequiredHeight <= 0.0f)
		return true;
	return vehicleRequiredHeight >= blockMinHeight;
}

// Overhangs closer than this along the route close the route edge in front of them.
constexpr float kOverhangRouteLookHU = 380.0f;
constexpr float kOverhangBlockSeconds = 90.0f;
constexpr float kOverhangBlockInterval = 1.0f;
// Trapped behind its own overhang blocks: forget those within this radius and drive for a while
// without setting new ones. Real contact is then left to the normal stuck handling.
constexpr float kOverhangReleaseRadiusHU = 1200.0f;
constexpr float kOverhangIgnoreSeconds = 20.0f;

// Per-vehicle memory of the overhang probe. A tree branch beside the route once closed every exit
// of the area a NF Heavy stood in; it parked there for five minutes (run 20261227-203928).
struct OverhangWatch
{
	float logAt = 0.0f;
	float nextBlockAt = 0.0f;
	float ignoreUntil = 0.0f;

	bool MayBlock(const float now) const { return now >= ignoreUntil && now >= nextBlockAt; }
	void OnBlocked(const float now) { nextBlockAt = now + kOverhangBlockInterval; }
	// No second release while the blocks are ignored anyway: the way out is closed for another reason.
	bool MayRelease(const float now) const { return now >= ignoreUntil; }
	void OnReleased(const float now) { ignoreUntil = now + kOverhangIgnoreSeconds; }
};

inline std::int16_t QuantizeHeightBucket(const float requiredHeight)
{
	if (requiredHeight <= 0.0f)
		return 0;
	return static_cast<std::int16_t>(std::lround(requiredHeight / 16.0f));
}

} // namespace EmpiresVehicleClearance

#endif // __BOT_EMPIRES_VEHICLE_CLEARANCE_H__
