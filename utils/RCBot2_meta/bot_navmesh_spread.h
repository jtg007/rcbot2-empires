// SDK-free infantry march lateral spread helpers (Playtest 10.12.: break up single-file
// infantry conga lines on wide corridors like emp_rainbowroad and emp_coast roads without
// squeezing narrow doorways, ladders, drops, or causing wall detours).
#ifndef BOT_NAVMESH_SPREAD_H
#define BOT_NAVMESH_SPREAD_H

#include <cmath>

namespace RCBotNavSpread
{
constexpr float kMinRouteDistForSpreadHU = 500.0f;
constexpr float kEndFadeMarginHU = 250.0f;
constexpr float kMaxCrossTrackOffsetHU = 320.0f;
constexpr float kCrossTrackSlopeWeight = 0.06f;
constexpr float kCrossTrackMaxFracOfSeg = 0.14f;

constexpr float kWidePortalMinHalfWidthHU = 72.0f;
constexpr float kWidePortalEdgeMarginHU = 48.0f;
constexpr float kWidePortalMaxOffsetHU = 160.0f;

// Stable, well-spaced lane preference in [-1, +1] for any positive bot identifier (userId or
// entity index) so consecutive bots on the same team fan out left / center / right across wide
// corridors instead of collapsing onto a single tile column.
inline float InfantryLanePreference(int botId)
{
	if (botId <= 0)
		return 0.0f;
	static const float kSlots[9] = {
		0.0f, -0.78f, 0.78f, -0.38f, 0.38f, -0.95f, 0.95f, -0.18f, 0.18f
	};
	const int idx = (botId - 1) % 9;
	return kSlots[idx];
}

struct InfantrySpreadContext
{
	bool active = false;
	float fromX = 0.0f;
	float fromY = 0.0f;
	float dirX = 1.0f;
	float dirY = 0.0f;
	float perpX = 0.0f;
	float perpY = 1.0f;
	float routeLen = 0.0f;
	float lanePref = 0.0f;
	float desiredLateral = 0.0f;
};

inline InfantrySpreadContext BuildInfantrySpreadContext(
	float fromX, float fromY, float toX, float toY, int botId)
{
	InfantrySpreadContext ctx;
	if (botId <= 0)
		return ctx;
	const float dx = toX - fromX;
	const float dy = toY - fromY;
	const float len = std::sqrt(dx * dx + dy * dy);
	if (len < kMinRouteDistForSpreadHU)
		return ctx;
	ctx.active = true;
	ctx.fromX = fromX;
	ctx.fromY = fromY;
	ctx.dirX = dx / len;
	ctx.dirY = dy / len;
	ctx.perpX = -ctx.dirY;
	ctx.perpY = ctx.dirX;
	ctx.routeLen = len;
	ctx.lanePref = InfantryLanePreference(botId);
	ctx.desiredLateral = ctx.lanePref * kMaxCrossTrackOffsetHU;
	return ctx;
}

// Gentle A* soft cost encouraging parallel navmesh tile columns across wide open roads/fields.
// Always >= 0 (admissible-friendly additive edge cost) and capped at <= 14% of segment distance so
// bots never detour around walls or enter hazards just to match a lateral preference.
inline float ComputeInfantryCorridorSpreadPenalty(
	const InfantrySpreadContext& ctx, float areaX, float areaY, float segDist)
{
	if (!ctx.active || segDist <= 1.0f)
		return 0.0f;
	const float rx = areaX - ctx.fromX;
	const float ry = areaY - ctx.fromY;
	const float along = rx * ctx.dirX + ry * ctx.dirY;
	if (along < kEndFadeMarginHU || along > ctx.routeLen - kEndFadeMarginHU)
		return 0.0f;
	const float lat = rx * ctx.perpX + ry * ctx.perpY;
	const float err = std::fabs(lat - ctx.desiredLateral);
	const float raw = err * kCrossTrackSlopeWeight;
	const float cap = segDist * kCrossTrackMaxFracOfSeg;
	return raw < cap ? raw : cap;
}

// Safe lateral offset along a shared portal between two navmesh areas.
// Collapses to 0 on narrow doorways/bridges/stairs (portalHalfWidth < 72 HU) and always keeps
// at least kWidePortalEdgeMarginHU (48 HU) clearance from both edges of the portal.
inline float ComputeWidePortalSpreadOffset(float lanePref, float portalHalfWidth)
{
	if (portalHalfWidth < kWidePortalMinHalfWidthHU)
		return 0.0f;
	const float usableHalf = portalHalfWidth - kWidePortalEdgeMarginHU;
	if (usableHalf <= 1.0f)
		return 0.0f;
	const float span = usableHalf < kWidePortalMaxOffsetHU ? usableHalf : kWidePortalMaxOffsetHU;
	float off = lanePref * span;
	if (off > usableHalf)
		off = usableHalf;
	else if (off < -usableHalf)
		off = -usableHalf;
	return off;
}

constexpr float kNarrowCorridorAreaWidthMaxHU = 40.0f;
constexpr float kNarrowDoorwayMinOpeningHU = 31.0f;
constexpr float kNarrowDoorwayMaxOpeningHU = 68.0f;
constexpr float kNarrowDoorwayMaxRecenterShiftHU = 16.0f;

// Given negative-side and positive-side brush wall coordinates measured perpendicular to a narrow
// navmesh corridor strip (< 40 HU wide, where 25 HU grid snapping can offset a 1-cell area by up
// to 12.5 HU from a 44-48 HU doorway's true center), writes the centered doorway coordinate and
// returns true when both jambs are hit and span a narrow doorway/chokepoint [31, 68] HU within
// +/-16 HU of areaCenter.
inline bool TryCenterNarrowCorridorCoord(
	float areaCenterCoord, float wallNegCoord, float wallPosCoord,
	bool hitNeg, bool hitPos, float* outCenteredCoord)
{
	if (outCenteredCoord != nullptr)
		*outCenteredCoord = areaCenterCoord;
	if (!hitNeg || !hitPos)
		return false;
	const float opening = wallPosCoord - wallNegCoord;
	if (opening < kNarrowDoorwayMinOpeningHU || opening > kNarrowDoorwayMaxOpeningHU)
		return false;
	const float centered = 0.5f * (wallNegCoord + wallPosCoord);
	if (std::fabs(centered - areaCenterCoord) > kNarrowDoorwayMaxRecenterShiftHU)
		return false;
	if (outCenteredCoord != nullptr)
		*outCenteredCoord = centered;
	return true;
}

inline float ComputeCenteredNarrowCorridorCoord(
	float areaCenterCoord, float wallNegCoord, float wallPosCoord,
	bool hitNeg, bool hitPos)
{
	float centered = areaCenterCoord;
	TryCenterNarrowCorridorCoord(
		areaCenterCoord, wallNegCoord, wallPosCoord, hitNeg, hitPos, &centered);
	return centered;
}
} // namespace RCBotNavSpread

#endif // BOT_NAVMESH_SPREAD_H
