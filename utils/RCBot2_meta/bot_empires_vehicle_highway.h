#pragma once
// Wave 4 (TODO 76 & TODO 77):
// 1. Tree & foliage prop recognition, APC cover-park tree-clutter rejection, and tree/shoulder
//    clearance-field halo seeding (Wave 4A / TODO 76).
// 2. Map-agnostic Geometric Terrain-Highway cost (all-direction slope/camber, neighbor surface
//    roughness, wide medial-axis highway centering) + exact Source doverlay_t 4-corner road-quad
//    tie-breaker (admissible >= 1.0x dist, zero effect on maps without road overlays) (Wave 4B-1).
// 3. Clearance-centered Elastic Corridor Spine smoothing between pinned precisePoints (Wave 4B-2).
// 4. Speed-adaptive steering slew-rate damping, smooth replan waypoint handoff, and situational
//    right-hand passing for oncoming friendly vehicles (Wave 4B-3).
//
// Header-only and engine-independent so all math & edge cases run in fast offline unit tests.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace EmpiresVehicleHighway
{

struct Vec2
{
	float x = 0.0f;
	float y = 0.0f;
};

struct PropCircle
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	float radius = 48.0f;
	bool isTree = false;
};

// ---------------------------------------------------------------------------
// 1. Wave 4A (TODO 76): Tree / Foliage Model Classification & Park Clutter
// ---------------------------------------------------------------------------
inline bool ContainsAsciiCaseInsensitive(const char* haystack, const char* needle)
{
	if (haystack == nullptr || needle == nullptr || needle[0] == '\0')
		return false;
	const std::size_t nLen = std::strlen(needle);
	for (const char* p = haystack; *p != '\0'; ++p)
	{
		std::size_t k = 0;
		while (k < nLen && p[k] != '\0' &&
			std::tolower(static_cast<unsigned char>(p[k])) ==
			std::tolower(static_cast<unsigned char>(needle[k])))
		{
			++k;
		}
		if (k == nLen)
			return true;
	}
	return false;
}

// Broadened from the old 3-word ("palm", "trees/", "polecluster") check so standalone tree
// models such as tree_orex.mdl, pine_*, birch_*, foliage/*, etc. get proper trunk & halo treatment.
inline bool IsTreeOrFoliagePropModel(const char* modelName)
{
	if (modelName == nullptr || modelName[0] == '\0')
		return false;
	// Exclude fallen logs/stumps/planters that behave like low walls rather than tall trunks if needed,
	// though solid>=2 props are already filtered by StaticPropObstacles.
	return ContainsAsciiCaseInsensitive(modelName, "palm") ||
		ContainsAsciiCaseInsensitive(modelName, "trees/") ||
		ContainsAsciiCaseInsensitive(modelName, "trees\\") ||
		ContainsAsciiCaseInsensitive(modelName, "tree_") ||
		ContainsAsciiCaseInsensitive(modelName, "/tree") ||
		ContainsAsciiCaseInsensitive(modelName, "\\tree") ||
		ContainsAsciiCaseInsensitive(modelName, "pine") ||
		ContainsAsciiCaseInsensitive(modelName, "spruce") ||
		ContainsAsciiCaseInsensitive(modelName, "birch") ||
		ContainsAsciiCaseInsensitive(modelName, "foliage") ||
		ContainsAsciiCaseInsensitive(modelName, "polecluster");
}

// Halo seed distance for a tree trunk in EnsureVehicleClearanceField():
// - Inside (radius + 48 HU): hardHazard = true (clearance 0).
// - Inside (radius + 165 HU): soft halo seed = max(15, dist - radius) so routes stay ~180-250 HU
//   off isolated roadside trunks in open ground without hard-blocking narrow avenues.
constexpr float kTreeHardPadHU = 48.0f;
constexpr float kTreeHaloPadHU = 165.0f;
constexpr float kEmbankmentShoulderTan = 0.384f; // tan(21 deg): road ditch / hill bank shoulder
constexpr float kEmbankmentShoulderSeedHU = 45.0f;

inline float ComputeTreeHaloClearanceSeed(const float dist2D, const float propRadius)
{
	const float freeGap = dist2D - propRadius;
	if (freeGap <= kTreeHardPadHU)
		return 0.0f;
	if (freeGap >= kTreeHaloPadHU)
		return -1.0f; // outside halo
	return (std::max)(15.0f, freeGap);
}

// APC cover-park & route-stage tree-clutter check (TODO 76):
// Flat building walls stay governed by ApcParkClearanceHalf (~98 HU) so APCs can still tuck tightly
// behind buildings/ridges, whereas thin tree trunks snag turning hulls and block troop exits:
//   - Reject if any tree trunk is closer than (tree.radius + vehicleHalf + 56 HU) (~192 HU for APC)
//   - Reject if >= 2 trees (or >= 3 solid props including >= 1 tree) lie within 340 HU around spot.
constexpr float kApcTreeSingleMarginHU = 56.0f;
constexpr float kApcTreeClusterRadiusHU = 340.0f;
constexpr float kApcTreeMaxZDiffHU = 220.0f;

inline bool IsParkSpotClutteredByTrees(const float spotX, const float spotY, const float spotZ,
	const float vehicleWidth, const PropCircle* props, const std::size_t propCount)
{
	if (props == nullptr || propCount == 0)
		return false;
	const float halfW = (std::max)(70.0f, vehicleWidth * 0.5f);
	int treesInCluster = 0;
	int propsInCluster = 0;
	for (std::size_t i = 0; i < propCount; ++i)
	{
		const PropCircle& p = props[i];
		if (std::fabs(p.z - spotZ) > kApcTreeMaxZDiffHU)
			continue;
		const float dx = p.x - spotX;
		const float dy = p.y - spotY;
		const float d = std::sqrt(dx * dx + dy * dy);
		if (p.isTree && d < p.radius + halfW + kApcTreeSingleMarginHU)
			return true;
		if (d <= kApcTreeClusterRadiusHU + p.radius)
		{
			++propsInCluster;
			if (p.isTree)
				++treesInCluster;
			if (treesInCluster >= 2 || (treesInCluster >= 1 && propsInCluster >= 3))
				return true;
		}
	}
	return false;
}

// ---------------------------------------------------------------------------
// 2. Wave 4B-1 (TODO 77a): Universal Geometric Terrain-Highway Cost +
//    Exact Source doverlay_t 4-Corner Road-Overlay Tie-Breaker
// ---------------------------------------------------------------------------

// Smooth all-direction slope & sidehill camber cost:
// Graded roads/streets sit at 0..4.9 deg (tan <= 0.085); 6..22 deg sidehills and banks cause
// VPhysics lateral slip, slower climb, and steering fight.
inline float ComputeTerrainSlopeCamberPenalty(const float inclineTan)
{
	constexpr float kFlatRoadMaxTan = 0.085f; // ~4.86 deg
	if (inclineTan <= kFlatRoadMaxTan)
		return 0.0f;
	const float excess = (std::min)(0.52f, inclineTan - kFlatRoadMaxTan);
	return (std::min)(0.85f, 3.0f * excess * std::sqrt(excess));
}

// Local neighbor surface roughness cost (mean |grad_u - grad_v| across drivable neighbors):
// Uniform ramps and flat roads have ~0 gradient jump; ditches, ridges, and craters have high kinks.
inline float ComputeTerrainRoughnessPenalty(const float meanGradDiff)
{
	constexpr float kSmoothMaxGradDiff = 0.06f;
	if (meanGradDiff <= kSmoothMaxGradDiff)
		return 0.0f;
	return (std::min)(0.60f, 2.2f * (meanGradDiff - kSmoothMaxGradDiff));
}

// Two-tier wide-corridor medial-axis preference (complements VehicleClearancePenaltyFactor):
// 1) Stronger tree/cliff margin buffer below 190 HU (+0.55 at 0 HU) so 100 HU off a tree is no
//    longer a tiny +5% cost.
// 2) Gentle highway-center preference up to 380 HU (+0.28 at 0 HU -> 0 at >= 380 HU) so wide
//    valleys/roads beat tight forest/cliff shortcuts on ALL maps without causing huge detours.
inline float ComputeWideHighwayClearancePenalty(const float clearanceHU)
{
	const float c = (std::max)(0.0f, clearanceHU);
	float pen = 0.0f;
	if (c < 190.0f)
	{
		const float t = (190.0f - c) / 190.0f;
		pen += 0.55f * t * t;
	}
	if (c < 380.0f)
	{
		const float tw = (380.0f - c) / 380.0f;
		pen += 0.28f * tw * tw;
	}
	return pen;
}

// Smooth endpoint taper: 0 within 320 HU of start or goal, ramping to 1 by 640 HU so factory exits,
// repair pad ramps, and tight front parking spots never pay highway-comfort penalties.
inline float ComputeHighwayEndpointTaper(const float distToStart2D, const float distToGoal2D)
{
	const float d = (std::min)(distToStart2D, distToGoal2D);
	if (d <= 320.0f)
		return 0.0f;
	if (d >= 640.0f)
		return 1.0f;
	return (d - 320.0f) / 320.0f;
}

// Exact material-name filter for BSP LUMP_OVERLAYS road/track decals (verified across all 25 Empires
// maps: catches sandtrack02a/b, road_overlay, road01a_overlay, trail01d, roadlines01a/b, silk_pathway2
// while rejecting signs, posters, craters, hazard stripes, wall stains, and railroad metaltrack).
inline bool IsRoadOverlayMaterialName(const char* matName)
{
	if (matName == nullptr || matName[0] == '\0')
		return false;
	if (ContainsAsciiCaseInsensitive(matName, "sign") ||
		ContainsAsciiCaseInsensitive(matName, "poster") ||
		ContainsAsciiCaseInsensitive(matName, "graffiti") ||
		ContainsAsciiCaseInsensitive(matName, "blood") ||
		ContainsAsciiCaseInsensitive(matName, "burn") ||
		ContainsAsciiCaseInsensitive(matName, "crater") ||
		ContainsAsciiCaseInsensitive(matName, "hazard") ||
		ContainsAsciiCaseInsensitive(matName, "metaltrack") ||
		ContainsAsciiCaseInsensitive(matName, "blend"))
	{
		return false;
	}
	return ContainsAsciiCaseInsensitive(matName, "track") ||
		ContainsAsciiCaseInsensitive(matName, "road") ||
		ContainsAsciiCaseInsensitive(matName, "trail") ||
		ContainsAsciiCaseInsensitive(matName, "pathway") ||
		ContainsAsciiCaseInsensitive(matName, "asphalt");
}

struct RoadOverlayQuad
{
	Vec2 corners[4];
	float minX = 0.0f;
	float minY = 0.0f;
	float maxX = 0.0f;
	float maxY = 0.0f;
	float z = 0.0f;
};

// Reconstruct exact world-space 2D quad from Source doverlay_t fields (vbsp/overlay.cpp:242-252):
//   basisU = (uvPoints[0].z, uvPoints[1].z, uvPoints[2].z)
//   basisV = cross(basisNormal, basisU) * (uvPoints[3].z != 0 ? -1 : +1)
//   worldCorner[k] = origin + uvPoints[k].x * basisU + uvPoints[k].y * basisV
// Returns false for vertical wall decals (|basisNormal.z| < 0.65) or tiny decals (< 140 HU long).
inline bool DecodeSourceOverlayWorldQuad(const float uvPointsFlat12[12], const float origin[3],
	const float basisNormal[3], RoadOverlayQuad& outQuad)
{
	if (uvPointsFlat12 == nullptr || origin == nullptr || basisNormal == nullptr)
		return false;
	if (std::fabs(basisNormal[2]) < 0.65f)
		return false;
	const float ux = uvPointsFlat12[2];
	const float uy = uvPointsFlat12[5];
	const float uz = uvPointsFlat12[8];
	const float uLen = std::sqrt(ux * ux + uy * uy + uz * uz);
	if (uLen < 0.5f)
		return false;

	float vx = basisNormal[1] * uz - basisNormal[2] * uy;
	float vy = basisNormal[2] * ux - basisNormal[0] * uz;
	float vz = basisNormal[0] * uy - basisNormal[1] * ux;
	if (uvPointsFlat12[11] != 0.0f)
	{
		vx = -vx;
		vy = -vy;
		vz = -vz;
	}
	(void)vz;

	outQuad.minX = 1.0e9f;
	outQuad.minY = 1.0e9f;
	outQuad.maxX = -1.0e9f;
	outQuad.maxY = -1.0e9f;
	outQuad.z = origin[2];
	for (int k = 0; k < 4; ++k)
	{
		const float pu = uvPointsFlat12[k * 3 + 0];
		const float pv = uvPointsFlat12[k * 3 + 1];
		const float wx = origin[0] + pu * ux + pv * vx;
		const float wy = origin[1] + pu * uy + pv * vy;
		outQuad.corners[k] = {wx, wy};
		outQuad.minX = (std::min)(outQuad.minX, wx);
		outQuad.minY = (std::min)(outQuad.minY, wy);
		outQuad.maxX = (std::max)(outQuad.maxX, wx);
		outQuad.maxY = (std::max)(outQuad.maxY, wy);
	}
	const float e0 = std::hypot(outQuad.corners[1].x - outQuad.corners[0].x,
		outQuad.corners[1].y - outQuad.corners[0].y);
	const float e1 = std::hypot(outQuad.corners[2].x - outQuad.corners[1].x,
		outQuad.corners[2].y - outQuad.corners[1].y);
	const float length = (std::max)(e0, e1);
	const float width = (std::min)(e0, e1);
	return length >= 140.0f && width >= 10.0f;
}

inline bool PointInPaddedOverlayQuad(const float px, const float py, const float pz,
	const RoadOverlayQuad& q, const float padXY = 135.0f, const float maxDz = 260.0f)
{
	if (px < q.minX - padXY || px > q.maxX + padXY ||
		py < q.minY - padXY || py > q.maxY + padXY ||
		std::fabs(pz - q.z) > maxDz)
	{
		return false;
	}
	float area2 = 0.0f;
	for (int i = 0; i < 4; ++i)
	{
		const Vec2& a = q.corners[i];
		const Vec2& b = q.corners[(i + 1) & 3];
		area2 += a.x * b.y - b.x * a.y;
	}
	const float sign = area2 >= 0.0f ? 1.0f : -1.0f;
	for (int i = 0; i < 4; ++i)
	{
		const Vec2& a = q.corners[i];
		const Vec2& b = q.corners[(i + 1) & 3];
		const float ex = b.x - a.x;
		const float ey = b.y - a.y;
		const float eLen = std::hypot(ex, ey);
		if (eLen < 1.0e-3f)
			continue;
		const float dIn = sign * (ex * (py - a.y) - ey * (px - a.x)) / eLen;
		if (dIn < -padXY)
			return false;
	}
	return true;
}

// Combined per-area static highway penalty (>= 0.0f always -> 1.0x A* heuristic stays 100% admissible!):
// - On maps with a real road-overlay network (mapHasRoadNetwork = true, >= 12 road areas), unpaved
//   areas pay +roadOffroadPenalty (default 0.16) while road-overlay areas with healthy clearance
//   (>= 110 HU, inclineTan <= 0.30) pay 0.0!
// - On the 16+ maps without road overlays, mapHasRoadNetwork = false -> 0.0 off-road surcharge,
//   and the geometric slope/camber + roughness + wide-clearance terms automatically guide routes
//   onto smooth valley/street centerlines!
inline float ComputeStaticAreaHighwayPenalty(const float inclineTan, const float neighborRoughness,
	const float clearanceHU, const bool mapHasRoadNetwork, const bool areaOnRoadOverlay,
	const float roadOffroadPenalty = 0.16f)
{
	float pen = ComputeTerrainSlopeCamberPenalty(inclineTan) +
		ComputeTerrainRoughnessPenalty(neighborRoughness) +
		ComputeWideHighwayClearancePenalty(clearanceHU);
	if (mapHasRoadNetwork && roadOffroadPenalty > 0.0f)
	{
		const bool validPavedLane = areaOnRoadOverlay && clearanceHU >= 110.0f && inclineTan <= 0.30f;
		if (!validPavedLane)
			pen += (std::min)(0.40f, roadOffroadPenalty);
	}
	return pen;
}

// ---------------------------------------------------------------------------
// 3. Wave 4B-2 (TODO 77b): Clearance-Centered Elastic Corridor Spine
// ---------------------------------------------------------------------------
// Callback interface so the pure algorithm runs in offline unit tests with synthetic corridors
// and in BuildVehiclePath() against live NavMesh + occupied + prop checks (zero ray traces).
struct CorridorProbeResult
{
	bool valid = false;
	float z = 0.0f;
	float clearanceHU = 0.0f;
};

struct CorridorPoint3D
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	bool pinned = false; // start, goal, precisePoints (tight gates), and near-endpoint points
};

// Pins narrow-choke waypoints (and immediate entry/exit neighbors around tight gates) even when
// BuildVehiclePath's hull-trace approachPoint check rejected emitting precisePoints (e.g. be_gate1).
inline void PinNarrowChokeNeighbors(std::vector<CorridorPoint3D>& pts, const float* clearances,
	const float vehicleWidth)
{
	const std::size_t n = pts.size();
	if (clearances == nullptr || n < 3)
		return;
	const float pinSelfClr = (std::max)(175.0f, vehicleWidth * 0.90f);
	const float pinNeighborClr = (std::max)(155.0f, vehicleWidth * 0.80f);
	std::vector<bool> extraPin(n, false);
	for (std::size_t i = 0; i < n; ++i)
	{
		if (clearances[i] < pinSelfClr)
			extraPin[i] = true;
		if (clearances[i] < pinNeighborClr)
		{
			if (i > 0)
				extraPin[i - 1] = true;
			if (i + 1 < n)
				extraPin[i + 1] = true;
		}
	}
	for (std::size_t i = 0; i < n; ++i)
	{
		if (extraPin[i])
			pts[i].pinned = true;
	}
}

// Relaxes unpinned interior waypoints along a planned vehicle path:
//   - Laplacian tension removes the 50-HU axis-aligned NavArea staircase (-60..75% turn sum)
//   - Perpendicular clearance gradient nudges curves gently away from inner trees/walls/cliffs
//     toward the corridor center (unlike shortest-chord Funnel, which cuts inner corners!)
//   - Never moves pinned points (precisePoints / gate entries / endpoints) and rejects any move
//     that leaves valid navmesh or drops clearance below safe floor.
template <typename ProbeFn>
inline int SmoothCorridorSpineElastic(std::vector<CorridorPoint3D>& pts, ProbeFn&& probePoint,
	const int iterations = 7, const float maxNeighborSpanHU = 460.0f)
{
	const std::size_t n = pts.size();
	if (n < 4 || iterations <= 0)
		return 0;

	std::vector<float> origClearance(n, 0.0f);
	for (std::size_t i = 0; i < n; ++i)
	{
		if (!pts[i].pinned)
		{
			const CorridorProbeResult pr = probePoint(pts[i].x, pts[i].y, pts[i].z);
			origClearance[i] = pr.valid ? pr.clearanceHU : 0.0f;
		}
	}

	int movedCount = 0;
	std::vector<CorridorPoint3D> next = pts;
	for (int it = 0; it < iterations; ++it)
	{
		const bool finalIter = (it + 1 == iterations);
		next = pts;
		for (std::size_t i = 1; i + 1 < n; ++i)
		{
			if (pts[i].pinned)
				continue;
			const CorridorPoint3D& prev = pts[i - 1];
			const CorridorPoint3D& cur = pts[i];
			const CorridorPoint3D& after = pts[i + 1];

			// 1. Laplacian midpoint pull (eliminates 50-HU staircase zigzags)
			const float midX = 0.5f * (prev.x + after.x);
			const float midY = 0.5f * (prev.y + after.y);
			float candX = cur.x + 0.45f * (midX - cur.x);
			float candY = cur.y + 0.45f * (midY - cur.y);
			const float refZ = 0.5f * (cur.z + 0.5f * (prev.z + after.z));

			// Guard neighbor spacing before running any NavMesh probes.
			if (std::hypot(candX - prev.x, candY - prev.y) > maxNeighborSpanHU ||
				std::hypot(after.x - candX, after.y - candY) > maxNeighborSpanHU)
			{
				continue;
			}

			CorridorProbeResult candPr = probePoint(candX, candY, refZ);
			if (!candPr.valid)
				continue;

			// 2. Gentle medial-axis centering away from asymmetric inner walls/trees (< 310 HU).
			// Skip lateral probes in wide open valleys (>= 310 HU clearance) to save 2/3 of probes.
			if (candPr.clearanceHU < 310.0f)
			{
				const float tx = after.x - prev.x;
				const float ty = after.y - prev.y;
				const float tLen = std::hypot(tx, ty);
				if (tLen > 1.0f)
				{
					const float nx = -ty / tLen;
					const float ny = tx / tLen;
					constexpr float kProbeStep = 68.0f;
					const CorridorProbeResult prL = probePoint(candX + nx * kProbeStep, candY + ny * kProbeStep, refZ);
					const CorridorProbeResult prR = probePoint(candX - nx * kProbeStep, candY - ny * kProbeStep, refZ);
					const float cL = prL.valid ? prL.clearanceHU : 0.0f;
					const float cR = prR.valid ? prR.clearanceHU : 0.0f;
					if ((std::min)(cL, cR) < 300.0f && std::fabs(cL - cR) > 15.0f)
					{
						const float push = (std::max)(-1.0f, (std::min)(1.0f, (cL - cR) / 280.0f)) * 14.0f;
						const float pushedX = candX + nx * push;
						const float pushedY = candY + ny * push;
						if (std::hypot(pushedX - prev.x, pushedY - prev.y) <= maxNeighborSpanHU &&
							std::hypot(after.x - pushedX, after.y - pushedY) <= maxNeighborSpanHU)
						{
							const CorridorProbeResult pushedPr = probePoint(pushedX, pushedY, refZ);
							if (pushedPr.valid)
							{
								candX = pushedX;
								candY = pushedY;
								candPr = pushedPr;
							}
						}
					}
				}
			}

			const float minAllowedClr = (std::min)(135.0f, origClearance[i] * 0.88f);
			if (candPr.clearanceHU < minAllowedClr)
				continue;

			// Verify segment midpoints on spans > 95 HU or on the final pass so chords never cut holes.
			const float spanPrev = std::hypot(candX - prev.x, candY - prev.y);
			const float spanAfter = std::hypot(after.x - candX, after.y - candY);
			if (finalIter || spanPrev > 95.0f)
			{
				const CorridorProbeResult midPrev = probePoint(0.5f * (prev.x + candX), 0.5f * (prev.y + candY),
					0.5f * (prev.z + candPr.z));
				if (!midPrev.valid || midPrev.clearanceHU < minAllowedClr * 0.85f)
					continue;
			}
			if (finalIter || spanAfter > 95.0f)
			{
				const CorridorProbeResult midAfter = probePoint(0.5f * (candX + after.x), 0.5f * (candY + after.y),
					0.5f * (candPr.z + after.z));
				if (!midAfter.valid || midAfter.clearanceHU < minAllowedClr * 0.85f)
					continue;
			}

			if (std::hypot(candX - cur.x, candY - cur.y) > 0.5f)
				++movedCount;
			next[i].x = candX;
			next[i].y = candY;
			next[i].z = candPr.z;
		}
		pts.swap(next);
	}

	// Prune nearly collinear redundant micro-waypoints (< 85 HU apart, < 7 deg kink, unpinned)
	// so Pure-Pursuit and routeIndex advance cleanly without micro-stepping.
	std::vector<CorridorPoint3D> pruned;
	pruned.reserve(pts.size());
	pruned.push_back(pts.front());
	for (std::size_t i = 1; i + 1 < pts.size(); ++i)
	{
		if (pts[i].pinned)
		{
			pruned.push_back(pts[i]);
			continue;
		}
		const CorridorPoint3D& a = pruned.back();
		const CorridorPoint3D& b = pts[i];
		const CorridorPoint3D& c = pts[i + 1];
		const float dAB = std::hypot(b.x - a.x, b.y - a.y);
		const float dAC = std::hypot(c.x - a.x, c.y - a.y);
		if (dAB < 85.0f && dAC <= maxNeighborSpanHU && dAC > 1.0f)
		{
			const float ux = (b.x - a.x) / (std::max)(1.0f, dAB);
			const float uy = (b.y - a.y) / (std::max)(1.0f, dAB);
			const float dBC = std::hypot(c.x - b.x, c.y - b.y);
			if (dBC > 1.0f)
			{
				const float vx = (c.x - b.x) / dBC;
				const float vy = (c.y - b.y) / dBC;
				if (ux * vx + uy * vy >= 0.992f) // <= ~7.2 deg kink
					continue;
			}
		}
		pruned.push_back(b);
	}
	pruned.push_back(pts.back());
	pts.swap(pruned);
	return movedCount;
}

// ---------------------------------------------------------------------------
// 4. Wave 4B-3 (TODO 77c): Steering Slew-Rate Damping, Smooth Replan Handoff
//    & Situational Right-Hand Passing for Oncoming Friendly Vehicles
// ---------------------------------------------------------------------------
struct LaneDriveState
{
	float prevSteerNorm = 0.0f;
	float lastSteerAt = -10.0f;
	float lastPassLogAt = 0.0f;

	void Reset()
	{
		prevSteerNorm = 0.0f;
		lastSteerAt = -10.0f;
	}
};

// Open-road steering slew damping must ONLY run during genuine on-route cruising — never during
// off-route maneuvers (!onRoute), tight passages/gates, repair-pad approach/ramp climb (where a
// 0.4 s counter-steer slew lag overshoots the pad centerline by ~45 HU into the ramp wall, 183835),
// or factory bay exits.
inline bool ShouldDampOpenRoadSteer(const bool onRoute, const bool tightPassage,
	const bool padInside, const bool drivingToPad, const bool exitingFactoryBay)
{
	return onRoute && !tightPassage && !padInside && !drivingToPad && !exitingFactoryBay;
}

// Speed-adaptive slew-rate limiter on routeSteer (-1..+1):
// - Eliminates high-speed left<->right fishtailing (37.5% sign flips in Coast playtest)
// - Unwinds back toward 0 faster than it winds up (zero overshoot!)
// - Instant 0-latency bypass whenever tightPassage, hazardOverride (ctx-steer/SafeHeading),
//   large turn (|errDeg| >= 26 deg), or low speed (< 150 HU/s) requires immediate full response!
inline float DampRouteSteerInput(const float rawSteerNorm, const float errDeg, const float speed,
	const bool tightPassage, const bool hazardOverride, const float now, LaneDriveState& state)
{
	const float clampedTarget = (std::max)(-1.0f, (std::min)(1.0f, rawSteerNorm));
	if (tightPassage || hazardOverride || std::fabs(errDeg) >= 26.0f || speed < 150.0f ||
		state.lastSteerAt < 0.0f || now < state.lastSteerAt || (now - state.lastSteerAt) > 0.35f)
	{
		state.prevSteerNorm = clampedTarget;
		state.lastSteerAt = now;
		return clampedTarget;
	}

	const float dt = (std::max)(0.001f, (std::min)(0.12f, now - state.lastSteerAt));
	state.lastSteerAt = now;

	const float speedBlend = (std::max)(0.0f, (std::min)(1.0f, (speed - 150.0f) / 450.0f));
	// Wind-up rate: 5.2/s at 150 HU/s down to 2.8/s at 600+ HU/s (~0.35 s full lock at top speed).
	// Unwind-toward-zero rate: always >= 5.5/s so straightening out never lags or overshoots.
	const float windRate = 5.2f - 2.4f * speedBlend;
	const bool unwinding = std::fabs(clampedTarget) < std::fabs(state.prevSteerNorm) &&
		(clampedTarget * state.prevSteerNorm >= 0.0f);
	const float maxDelta = (unwinding ? 5.8f : windRate) * dt;
	const float delta = clampedTarget - state.prevSteerNorm;
	if (std::fabs(delta) <= maxDelta)
		state.prevSteerNorm = clampedTarget;
	else
		state.prevSteerNorm += (delta > 0.0f ? maxDelta : -maxDelta);
	return state.prevSteerNorm;
}

// On route refresh while already cruising, skip the immediate start-portal kink (within ~180 HU
// of origin) when the next point lies cleanly ahead along our current heading.
inline std::size_t PickSmoothReplanStartIndex(const Vec2& origin, const float headingDeg,
	const float speed, const float vehicleWidth, const Vec2* routePts, const bool* isPrecise,
	const std::size_t routeCount)
{
	if (routePts == nullptr || routeCount <= 2 || speed < 120.0f)
		return routeCount >= 2 ? 1u : 0u;
	constexpr float kDegToRad = 3.14159265f / 180.0f;
	const float hx = std::cos(headingDeg * kDegToRad);
	const float hy = std::sin(headingDeg * kDegToRad);
	const float minLook = (std::max)(185.0f, vehicleWidth * 1.05f);
	std::size_t idx = 1u;
	while (idx + 1 < routeCount && idx < 4u)
	{
		if (isPrecise != nullptr && isPrecise[idx])
			break;
		const float dx = routePts[idx].x - origin.x;
		const float dy = routePts[idx].y - origin.y;
		const float d = std::hypot(dx, dy);
		if (d >= minLook)
			break;
		const float nx = routePts[idx + 1].x - origin.x;
		const float ny = routePts[idx + 1].y - origin.y;
		const float nd = std::hypot(nx, ny);
		if (nd < 1.0f || nd > 750.0f || (nx * hx + ny * hy) / nd < 0.35f)
			break;
		++idx;
	}
	return idx;
}

// Situational right-hand passing ("Rechtsfahrgebot bei Gegenverkehr"):
// Strictly gated on non-combat open-corridor transit so two friendly tanks orbiting an enemy CV
// or maneuvering near a destination never push each other sideways into base walls (run 180849).
inline bool ShouldApplyOncomingLanePass(const bool hasCombatTarget, const bool fightMove,
	const bool retreating, const bool padInside, const bool billNye, const bool tightNow,
	const float speed, const std::size_t routeSize, const float distToRouteGoal2D)
{
	if (hasCombatTarget || fightMove || retreating || padInside || billNye || tightNow)
		return false;
	if (speed < 90.0f || routeSize < 5u || distToRouteGoal2D < 1400.0f)
		return false;
	return true;
}

// When an oncoming friendly driven vehicle is within 1150 HU in our forward corridor, compute a
// bounded right-hand lateral offset perpendicular to the forward route tangent.
struct OncomingFriendlyVehicle
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	float headingDeg = 0.0f;
	float speed = 0.0f;
};

inline float ComputeOncomingRightLaneOffset(const Vec2& origin, const float originZ,
	const Vec2& routeTangentUnit, const float vehicleWidth,
	const OncomingFriendlyVehicle* allies, const std::size_t allyCount)
{
	if (allies == nullptr || allyCount == 0)
		return 0.0f;
	const float tLen = std::hypot(routeTangentUnit.x, routeTangentUnit.y);
	if (tLen < 0.5f)
		return 0.0f;
	const float tx = routeTangentUnit.x / tLen;
	const float ty = routeTangentUnit.y / tLen;
	constexpr float kDegToRad = 3.14159265f / 180.0f;

	float closestDist = 1.0e9f;
	for (std::size_t i = 0; i < allyCount; ++i)
	{
		const OncomingFriendlyVehicle& a = allies[i];
		if (std::fabs(a.z - originZ) > 220.0f)
			continue;
		const float dx = a.x - origin.x;
		const float dy = a.y - origin.y;
		const float dist = std::hypot(dx, dy);
		if (dist < 140.0f || dist > 1150.0f)
			continue;
		const float forwardDot = (dx * tx + dy * ty) / dist;
		if (forwardDot < 0.45f) // outside ~63 deg forward cone
			continue;
		// Lateral separation relative to our corridor axis: skip if already well clear (> 2.2 widths)
		const float lat = std::fabs(-ty * dx + tx * dy);
		if (lat > (std::max)(280.0f, vehicleWidth * 1.8f))
			continue;
		const float ahx = std::cos(a.headingDeg * kDegToRad);
		const float ahy = std::sin(a.headingDeg * kDegToRad);
		const float headingDot = tx * ahx + ty * ahy;
		if (headingDot > -0.35f) // not facing/driving oncoming
			continue;
		if (dist < closestDist)
			closestDist = dist;
	}
	if (closestDist > 1150.0f)
		return 0.0f;
	// Desired right-hand shift: ~0.80 * width (clamped 110..165 HU) so two oncoming vehicles each
	// yield half a lane to their own right and pass with ~220-330 HU combined lateral separation.
	return (std::max)(110.0f, (std::min)(165.0f, vehicleWidth * 0.80f));
}

// Selects the true unobstructed bay lateral offset (along perp = (-dir.y, dir.x)) across a repair
// station's open drive-through axis from lateral hull + roof clearance trace fractions in [0..1].
// Shifts entries & ramp tracking ~40-55 HU away from asymmetric side consoles / 210-HU crane arms
// (Crossroads 184636: x=688 hit physbox & min_block_h=210 while x=740 had 237 HU free & 0 danger),
// and averages symmetric pads cleanly to 0.0f.
inline float SelectBestPadBayLateralOffset(const float* lateralOffsetsHU, const float* hullFracs,
	const float* roofFracs, const std::size_t sampleCount)
{
	if (lateralOffsetsHU == nullptr || hullFracs == nullptr || roofFracs == nullptr || sampleCount == 0)
		return 0.0f;
	float bestScore = -1.0f;
	for (std::size_t i = 0; i < sampleCount; ++i)
	{
		const float s = 0.72f * hullFracs[i] + 0.28f * roofFracs[i];
		if (s > bestScore)
			bestScore = s;
	}
	if (bestScore <= 0.15f)
		return 0.0f;
	float sumLat = 0.0f;
	int count = 0;
	for (std::size_t i = 0; i < sampleCount; ++i)
	{
		const float s = 0.72f * hullFracs[i] + 0.28f * roofFracs[i];
		if (s >= bestScore - 0.04f)
		{
			sumLat += lateralOffsetsHU[i];
			++count;
		}
	}
	return count > 0 ? (sumLat / static_cast<float>(count)) : 0.0f;
}

} // namespace EmpiresVehicleHighway
