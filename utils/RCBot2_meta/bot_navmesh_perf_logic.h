#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <queue>
#include <unordered_set>
#include <utility>
#include <vector>

namespace RCBotNavPerf
{

// Vehicles (half-width >= 48 HU) plan detours on a 64-HU grid (~4x fewer cells).
// Huge footprints (> 1.1M sq HU: vehicle factory / repair station) use 48-HU on foot;
// barracks (~850k sq HU) and smaller buildings/walls keep 32-HU doorway precision.
inline float DetourCellSize(const float detourHalf, const float boxArea2D = 0.0f)
{
	if (detourHalf >= 48.0f)
		return 64.0f;
	if (boxArea2D > 1100000.0f)
		return 48.0f;
	return 32.0f;
}

// Round planeZ UP to an 8-HU boundary so sloped-ground routes share cached detour grids
// without clipping into ground slightly below the quantized plane.
inline float QuantizeDetourPlaneZ(const float z)
{
	return std::ceil(z / 8.0f) * 8.0f;
}

// Coarse quantization (16 HU) for nearby-building signature so small CV nudges do not
// thrash every building's detour grid cache in base.
inline int QuantizeDetourSigCoord(const float v)
{
	return static_cast<int>(std::floor(v / 16.0f));
}

// 10-HU bucket for StaticClutterCounts so alternating chassis (AFV/APC/Medium/Heavy/CV)
// never thrash a single global clutter map.
inline int StaticClutterHalfBucket(const float vehicleHalf)
{
	const float clamped = (std::max)(16.0f, vehicleHalf);
	return static_cast<int>(std::lround(clamped / 10.0f));
}

// Upper Z search bound for one detour grid cell. Vehicles never spawn on elevated
// infantry barracks floors (+128 HU); infantry outside the building only needs a local
// slope rise allowance, while cells inside a spawn building cover up to spawnCeiling.
inline float DetourLocalCeiling(const float localFloorZ, const float spawnCeiling,
	const bool forVehicle, const bool isWall, const bool fromInBox, const bool cellInBox)
{
	if (forVehicle)
		return localFloorZ + (fromInBox && cellInBox ? 32.0f : 16.0f);
	float ceilZ = localFloorZ + (isWall ? 64.0f : 32.0f);
	if (fromInBox && cellInBox && spawnCeiling > ceilZ)
		ceilZ = spawnCeiling;
	return ceilZ;
}

// Standing hulls are 72 HU tall and bots step up 18 HU, so 32-HU coarse Z stepping with
// 8-HU downward refinement never misses a walkable floor while halving traces on solid cells.
inline float DetourCoarseStep() { return 32.0f; }
inline float DetourFineStep() { return 8.0f; }

// When inside a building whose floor slab blocks localFloorZ and whose doorway lintel blocks
// localCeil (e.g. NF barracks: floor +16, lintel +112 -> valid standing Z in [+16..+39], while
// localCeil - localFloorZ == 32), step with a finer interval so the open doorway band is not skipped.
inline float DetourInsideFallbackStep(const float localFloorZ, const float localCeil)
{
	const float span = localCeil - localFloorZ;
	if (span <= DetourCoarseStep() + 0.1f)
		return DetourFineStep();
	return DetourCoarseStep() * 0.5f;
}

// Early termination for PlanDetourFast when target lies inside the padded building box.
// Replaces the old 0-heuristic full-grid Dijkstra flood with guided A* that stops once
// it reaches the target (non-solid) or the closest reachable building perimeter (solid).
inline bool ShouldStopTargetInBoxSearch(const bool targetSolid, const float bestDist,
	const float cellSize, const int expansionsSinceBest)
{
	if (!targetSolid)
		return bestDist <= cellSize * 1.5f;
	if (bestDist <= cellSize * 2.5f)
		return true;
	return expansionsSinceBest >= 96;
}

// Build candidate (dx, dy) grid offsets around (entryCellX, entryCellY) within maxDist,
// ordered nearest-first so start-cell search evaluates only 1-4 cells instead of 144.
struct GridCellOffset
{
	int dx = 0;
	int dy = 0;
	float dist2 = 0.0f;
};

inline std::vector<GridCellOffset> BuildNearestStartOffsets(const float fracX, const float fracY,
	const float cellSize, const float maxDist)
{
	const int r = static_cast<int>(std::ceil(maxDist / cellSize)) + 1;
	const float maxDist2 = maxDist * maxDist;
	std::vector<GridCellOffset> out;
	out.reserve(static_cast<std::size_t>((2 * r + 1) * (2 * r + 1)));
	for (int dy = -r; dy <= r; ++dy)
		for (int dx = -r; dx <= r; ++dx)
		{
			const float rx = (static_cast<float>(dx) - fracX) * cellSize;
			const float ry = (static_cast<float>(dy) - fracY) * cellSize;
			const float d2 = rx * rx + ry * ry;
			if (d2 <= maxDist2)
				out.push_back({dx, dy, d2});
		}
	std::sort(out.begin(), out.end(), [](const GridCellOffset& a, const GridCellOffset& b) {
		if (a.dist2 != b.dist2)
			return a.dist2 < b.dist2;
		if (a.dy != b.dy)
			return a.dy < b.dy;
		return a.dx < b.dx;
	});
	return out;
}

// Redundant vehicle A* pass filters:
// - Dropping blockedStartExits can only help if Pass 1 failed to visit at least one of them.
// - Relaxing strictNarrow can only help if the strict pass actually hit a strict-narrow block.
inline bool ShouldRetryWithoutStartBlocks(const bool hadBlockedStartExits,
	const bool anyBlockedStartUnvisited)
{
	return hadBlockedStartExits && anyBlockedStartUnvisited;
}

inline bool ShouldRetryRelaxedNarrow(const bool sawStrictNarrowBlock)
{
	return sawStrictNarrowBlock;
}

// Directed reachability summary computed via iterative Tarjan SCC + forward/reverse BFS
// from the largest SCC (main playable ground). Catches one-way high cliff ledges that
// undirected component checks misclassify as reachable from ground (e.g. Palmbay 127174).
struct DirectedMainReachability
{
	int sccCount = 0;
	int mainScc = -1;
	int mainSccSize = 0;
	std::vector<int> sccOf;
	std::vector<bool> reachableFromMain; // mainScc ->* node
	std::vector<bool> canReachMain;      // node ->* mainScc

	// True when 'goal' is provably unreachable from 'start' in the static directed graph.
	bool IsDefinitelyUnreachable(const int start, const int goal) const
	{
		if (start < 0 || goal < 0 ||
			static_cast<std::size_t>(start) >= sccOf.size() ||
			static_cast<std::size_t>(goal) >= sccOf.size())
			return false;
		if (sccOf[start] == sccOf[goal])
			return false;
		// From inside the main SCC, only nodes in reachableFromMain can ever be reached.
		if (sccOf[start] == mainScc && !reachableFromMain[goal])
			return true;
		// From a sink outside mainScc that cannot reach mainScc, nothing in canReachMain
		// (wait: only mainScc and ancestors of mainScc are guaranteed unreachable from a sink!).
		// Specifically, if start cannot reach mainScc AND goal CAN reach mainScc (including mainScc itself),
		// then if start could reach goal, start would reach mainScc — contradiction!
		if (!canReachMain[start] && canReachMain[goal])
			return true;
		return false;
	}
};

inline DirectedMainReachability ComputeDirectedMainReachability(
	const int nodeCount, const std::vector<std::vector<int>>& adj)
{
	DirectedMainReachability res;
	if (nodeCount <= 0)
		return res;

	const std::size_t n = static_cast<std::size_t>(nodeCount);
	std::vector<int> index(n, -1);
	std::vector<int> lowlink(n, 0);
	std::vector<bool> onStack(n, false);
	std::vector<int> tarjanStack;
	tarjanStack.reserve(n);
	res.sccOf.assign(n, -1);

	struct Frame { int v; std::size_t nextEdge; };
	std::vector<Frame> callStack;
	callStack.reserve(n);
	int nextIndex = 0;
	std::vector<int> sccSizes;

	for (int root = 0; root < nodeCount; ++root)
	{
		if (index[root] != -1)
			continue;
		index[root] = lowlink[root] = nextIndex++;
		tarjanStack.push_back(root);
		onStack[root] = true;
		callStack.push_back({root, 0});

		while (!callStack.empty())
		{
			Frame& f = callStack.back();
			const int v = f.v;
			if (f.nextEdge < adj[v].size())
			{
				const int w = adj[v][f.nextEdge++];
				if (w < 0 || w >= nodeCount)
					continue;
				if (index[w] == -1)
				{
					index[w] = lowlink[w] = nextIndex++;
					tarjanStack.push_back(w);
					onStack[w] = true;
					callStack.push_back({w, 0});
				}
				else if (onStack[w])
				{
					if (index[w] < lowlink[v])
						lowlink[v] = index[w];
				}
			}
			else
			{
				if (lowlink[v] == index[v])
				{
					const int cid = res.sccCount++;
					int sz = 0;
					while (true)
					{
						const int w = tarjanStack.back();
						tarjanStack.pop_back();
						onStack[w] = false;
						res.sccOf[w] = cid;
						++sz;
						if (w == v)
							break;
					}
					sccSizes.push_back(sz);
					if (sz > res.mainSccSize)
					{
						res.mainSccSize = sz;
						res.mainScc = cid;
					}
				}
				callStack.pop_back();
				if (!callStack.empty())
				{
					const int p = callStack.back().v;
					if (lowlink[v] < lowlink[p])
						lowlink[p] = lowlink[v];
				}
			}
		}
	}

	res.reachableFromMain.assign(n, false);
	res.canReachMain.assign(n, false);
	if (res.mainScc < 0)
		return res;

	// Forward BFS from mainScc
	std::vector<int> queue;
	queue.reserve(n);
	for (int i = 0; i < nodeCount; ++i)
		if (res.sccOf[i] == res.mainScc)
		{
			res.reachableFromMain[i] = true;
			queue.push_back(i);
		}
	for (std::size_t q = 0; q < queue.size(); ++q)
	{
		const int v = queue[q];
		for (const int w : adj[v])
			if (w >= 0 && w < nodeCount && !res.reachableFromMain[w])
			{
				res.reachableFromMain[w] = true;
				queue.push_back(w);
			}
	}

	// Reverse adjacency + reverse BFS into mainScc
	std::vector<std::vector<int>> radj(n);
	for (int v = 0; v < nodeCount; ++v)
		for (const int w : adj[v])
			if (w >= 0 && w < nodeCount)
				radj[w].push_back(v);

	queue.clear();
	for (int i = 0; i < nodeCount; ++i)
		if (res.sccOf[i] == res.mainScc)
		{
			res.canReachMain[i] = true;
			queue.push_back(i);
		}
	for (std::size_t q = 0; q < queue.size(); ++q)
	{
		const int v = queue[q];
		for (const int w : radj[v])
			if (!res.canReachMain[w])
			{
				res.canReachMain[w] = true;
				queue.push_back(w);
			}
	}

	return res;
}

// TODO 5.16 (AP 6): Crouch-jump step-up rescue for unreachable high pockets (e.g. emp_dmz_b1
// northflag rock: 31717 -> 18257 drop is 60.7 HU; Empires max crouch-jump is 68 HU) AND sunken
// low bases/pockets whose only exit into mainScc climbs 40..64 HU (e.g. emp_boohouse_b1 NF porch
// -> house window sill +50..63 HU, where House->NF drop gave reachableFromMain=true, canReachMain=false).
constexpr float kMaxCrouchJumpClimbHeight = 64.0f;

inline bool IsCrouchJumpRescueStep(float dropDz)
{
	return dropDz > 40.0f && dropDz <= kMaxCrouchJumpClimbHeight;
}

inline bool ShouldAddCrouchJumpRescueClimb(const DirectedMainReachability& reach,
	int lowIdx, int highIdx, float riseFromLow)
{
	if (!IsCrouchJumpRescueStep(riseFromLow))
		return false;
	if (lowIdx < 0 || highIdx < 0 || lowIdx == highIdx)
		return false;
	const std::size_t low = static_cast<std::size_t>(lowIdx);
	const std::size_t high = static_cast<std::size_t>(highIdx);
	if (low >= reach.reachableFromMain.size() || high >= reach.reachableFromMain.size() ||
		low >= reach.canReachMain.size() || high >= reach.canReachMain.size())
		return false;
	// 1. High plateau unreachable from mainScc (mainScc reaches lowIdx, cannot yet reach highIdx).
	if (reach.reachableFromMain[low] && !reach.reachableFromMain[high])
		return true;
	// 2. Low sunken pocket/base unable to climb back into mainScc (lowIdx cannot reach mainScc, highIdx can).
	if (!reach.canReachMain[low] && reach.canReachMain[high])
		return true;
	return false;
}

// Cardinal gap test for bridging pre-generated .nav components separated by a trigger-broken
// func_breakable doorway (e.g. emp_boohouse_b1 reveal_eyes_break 50-HU gap across y=975..1025).
// outDir is 0=NORTH(-Y), 1=EAST(+X), 2=SOUTH(+Y), 3=WEST(-X) matching Source NavDirType.
struct NavArea2DBox
{
	float nwX = 0.0f, nwY = 0.0f;
	float seX = 0.0f, seY = 0.0f;
};

inline bool MatchCardinalBreakableGap(const NavArea2DBox& a, const NavArea2DBox& b,
	float maxGapXY, float minSharedWidth, int& outDir, float& outMidX, float& outMidY)
{
	outDir = -1;
	// NORTH (-Y): b lies north of a (b.seY <= a.nwY)
	if (b.seY <= a.nwY + 1.0f)
	{
		const float gap = (std::max)(0.0f, a.nwY - b.seY);
		const float loX = (std::max)(a.nwX, b.nwX);
		const float hiX = (std::min)(a.seX, b.seX);
		if (gap <= maxGapXY && (hiX - loX) >= minSharedWidth)
		{
			outDir = 0; // NORTH
			outMidX = 0.5f * (loX + hiX);
			outMidY = 0.5f * (a.nwY + b.seY);
			return true;
		}
	}
	// SOUTH (+Y): b lies south of a (a.seY <= b.nwY)
	if (a.seY <= b.nwY + 1.0f)
	{
		const float gap = (std::max)(0.0f, b.nwY - a.seY);
		const float loX = (std::max)(a.nwX, b.nwX);
		const float hiX = (std::min)(a.seX, b.seX);
		if (gap <= maxGapXY && (hiX - loX) >= minSharedWidth)
		{
			outDir = 2; // SOUTH
			outMidX = 0.5f * (loX + hiX);
			outMidY = 0.5f * (a.seY + b.nwY);
			return true;
		}
	}
	// EAST (+X): b lies east of a (a.seX <= b.nwX)
	if (a.seX <= b.nwX + 1.0f)
	{
		const float gap = (std::max)(0.0f, b.nwX - a.seX);
		const float loY = (std::max)(a.nwY, b.nwY);
		const float hiY = (std::min)(a.seY, b.seY);
		if (gap <= maxGapXY && (hiY - loY) >= minSharedWidth)
		{
			outDir = 1; // EAST
			outMidX = 0.5f * (a.seX + b.nwX);
			outMidY = 0.5f * (loY + hiY);
			return true;
		}
	}
	// WEST (-X): b lies west of a (b.seX <= a.nwX)
	if (b.seX <= a.nwX + 1.0f)
	{
		const float gap = (std::max)(0.0f, a.nwX - b.seX);
		const float loY = (std::max)(a.nwY, b.nwY);
		const float hiY = (std::min)(a.seY, b.seY);
		if (gap <= maxGapXY && (hiY - loY) >= minSharedWidth)
		{
			outDir = 3; // WEST
			outMidX = 0.5f * (a.nwX + b.seX);
			outMidY = 0.5f * (loY + hiY);
			return true;
		}
	}
	return false;
}

inline bool NeedsLedgeCrouchJump(float stepDz, float dist2D)
{
	return stepDz > 36.0f && stepDz <= 66.0f && dist2D < 96.0f;
}

// Stack-backed pointer deduplication set for local NavMesh spatial-grid queries.
// Avoids mutating CNavArea::m_nearNavSearchMarker across areas (zero dirty cache
// lines, re-entrant, immune to static searchMarker collisions across query types).
class LocalVisitedPointerSet
{
public:
	static constexpr std::size_t kInlineCapacity = 256u; // power of 2
	static constexpr std::size_t kInlineMask = kInlineCapacity - 1u;
	static constexpr std::size_t kInlineLoadLimit = 160u;

	LocalVisitedPointerSet() = default;
	LocalVisitedPointerSet(const LocalVisitedPointerSet&) = delete;
	LocalVisitedPointerSet& operator=(const LocalVisitedPointerSet&) = delete;

	bool Insert(const void* ptr)
	{
		if (ptr == nullptr)
			return false;
		if (!m_useOverflow)
		{
			std::size_t slot = HashPtr(ptr) & kInlineMask;
			for (;;)
			{
				const void* cur = m_inline[slot];
				if (cur == ptr)
					return false;
				if (cur == nullptr)
				{
					if (m_inlineCount < kInlineLoadLimit)
					{
						m_inline[slot] = ptr;
						++m_inlineCount;
						return true;
					}
					SpillToOverflow();
					break;
				}
				slot = (slot + 1u) & kInlineMask;
			}
		}
		return m_overflow.insert(ptr).second;
	}

	bool Overflowed() const { return m_useOverflow; }

private:
	static std::size_t HashPtr(const void* ptr)
	{
		std::uintptr_t v = reinterpret_cast<std::uintptr_t>(ptr);
		v ^= v >> 16;
		v *= 0x45d9f3bu;
		v ^= v >> 16;
		return static_cast<std::size_t>(v);
	}

	void SpillToOverflow()
	{
		m_useOverflow = true;
		m_overflow.reserve(kInlineCapacity * 2u);
		for (std::size_t i = 0; i < kInlineCapacity; ++i)
		{
			if (m_inline[i] != nullptr)
				m_overflow.insert(m_inline[i]);
		}
	}

	const void* m_inline[kInlineCapacity] = {};
	std::size_t m_inlineCount = 0u;
	bool m_useOverflow = false;
	std::unordered_set<const void*> m_overflow;
};

// TODO 3.6b: Detour grid cells outside the building box that sit off the NavMesh
// (e.g. over the void off emp_rainbowroad_b4 outer refinery platform corners) must have
// solid world floor within kDetourMaxFloorDrop below the cell height; otherwise empty
// air passed HullHitsWorld() and routed bots straight off the cliff into void-suicide.
constexpr float kDetourMaxFloorDrop = 128.0f;

inline bool DetourCellFloorAllowed(const bool hasNavMeshFloor, const bool cellInBox,
	const bool worldFloorHit, const float cellZ, const float floorZ)
{
	if (hasNavMeshFloor || cellInBox)
		return true;
	if (!worldFloorHit)
		return false;
	return (cellZ - floorZ) <= kDetourMaxFloorDrop;
}

// TODO 48: A failed cross-map vehicle route (10,000+ HU) must not falsely return
// VEHICLE_CLIP_BLOCKED just because a straight air-line from `near` to `walkGoal` crosses
// an unrelated mid-map func_vehicleclip (caused u21 handbrake freeze in open emp_coast NF base).
// Only classify as VEHICLE_CLIP_BLOCKED when `near` actually stops right before the clip.
constexpr float kVehicleClipReportMaxGapHU = 1400.0f;

inline bool ShouldReportVehicleClipBlocked(const float nearToGoalDist2D, const bool clipOnNearToGoal)
{
	return clipOnNearToGoal && nearToGoalDist2D <= kVehicleClipReportMaxGapHU;
}

// TODO 48 (Stage 1): Static per-area NavMesh vehicle clearance distance-field.
// Computed once per map load via bounded multi-source Dijkstra from cliff edges, steep slopes,
// deep water, and narrow/prop-choked areas. O(1) array lookup during A* steers vehicle routes
// smoothly down the center of wide roads instead of hugging >45 deg cliff lips or roadside rocks.
constexpr float kMaxVehicleClearanceHU = 450.0f;

struct VehicleClearanceNode
{
	float centerX = 0.0f;
	float centerY = 0.0f;
	float minExtent = 0.0f;
	float seedOverrideHU = -1.0f; // >= 0: soft hazard/halo seed (e.g. tree halo, >21 deg shoulder)
	bool hardHazard = false;     // steep >30 deg, crouch/jump, deep water, or static-narrow/prop-choked
	bool openEdgeBorder = false; // missing drivable vehicle neighbor on at least one cardinal side
};

inline std::vector<float> ComputeVehicleClearanceField(const std::vector<VehicleClearanceNode>& nodes,
	const std::vector<std::vector<int>>& undirectedAdj, const float maxDist = kMaxVehicleClearanceHU)
{
	const std::size_t n = nodes.size();
	std::vector<float> dist(n, maxDist);
	if (n == 0 || maxDist <= 0.0f)
		return dist;

	using Entry = std::pair<float, int>;
	std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> pq;

	for (std::size_t i = 0; i < n; ++i)
	{
		const VehicleClearanceNode& node = nodes[i];
		float seed = maxDist;
		if (node.hardHazard)
			seed = 0.0f;
		else if (node.openEdgeBorder)
			seed = (std::min)(maxDist, (std::min)(120.0f, (std::max)(0.0f, node.minExtent * 0.5f)));
		if (!node.hardHazard && node.seedOverrideHU >= 0.0f)
			seed = (std::min)(seed, (std::min)(maxDist, node.seedOverrideHU));
		if (seed < dist[i])
		{
			dist[i] = seed;
			pq.push(Entry(seed, static_cast<int>(i)));
		}
	}

	while (!pq.empty())
	{
		const Entry cur = pq.top();
		pq.pop();
		const float d = cur.first;
		const int u = cur.second;
		if (u < 0 || static_cast<std::size_t>(u) >= n)
			continue;
		if (d > dist[static_cast<std::size_t>(u)] + 1e-3f)
			continue;
		if (static_cast<std::size_t>(u) >= undirectedAdj.size())
			continue;
		const VehicleClearanceNode& nu = nodes[static_cast<std::size_t>(u)];
		for (const int v : undirectedAdj[static_cast<std::size_t>(u)])
		{
			if (v < 0 || static_cast<std::size_t>(v) >= n)
				continue;
			const VehicleClearanceNode& nv = nodes[static_cast<std::size_t>(v)];
			const float dx = nv.centerX - nu.centerX;
			const float dy = nv.centerY - nu.centerY;
			const float step = std::sqrt(dx * dx + dy * dy);
			const float nd = d + step;
			if (nd < dist[static_cast<std::size_t>(v)])
			{
				dist[static_cast<std::size_t>(v)] = nd;
				pq.push(Entry(nd, v));
			}
		}
	}
	return dist;
}

// Smooth quadratic A* centerline preference: zero cost in road centers (>= max(150, width * 0.85))
// and near start/goal (<= 320 HU), ramping up to +0.45x dist right against a cliff lip or rock border
// (strong ~10:1 preference over cliff-hugging diagonals while keeping A* heuristic expansion tight).
inline float VehicleClearancePenaltyFactor(const float clearanceHU, const float vehicleWidth,
	const float distToStart2D, const float distToGoal2D)
{
	if (distToStart2D <= 320.0f || distToGoal2D <= 320.0f)
		return 0.0f;
	const float desired = (std::max)(150.0f, vehicleWidth * 0.85f);
	if (clearanceHU >= desired)
		return 0.0f;
	const float clamped = (std::max)(0.0f, clearanceHU);
	const float t = (desired - clamped) / desired;
	return 0.45f * t * t;
}

} // namespace RCBotNavPerf
