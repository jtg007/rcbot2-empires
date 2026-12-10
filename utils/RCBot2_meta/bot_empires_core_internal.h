#pragma once
// Internal cross-TU declarations shared solely by the split core CBotEmpires
// translation units (bot_empires.cpp, bot_empires_build_ops.cpp,
// bot_empires_squad.cpp, bot_empires_spawn.cpp).
// Include after bot_empires.h and the standard Empires headers.

#include <cstdint>

namespace EmpiresEngineerSurface
{
	struct BuildingObb;
	enum class BuildingSurfaceKind;
}

namespace RCBotEmpiresSquadRuntime
{
	class Adapter;
}

namespace RCBotSquadOrder
{
	class SquadIdentityTracker;
	class SquadMoveRecipient;
	struct NavigationIntentRequest;
}

struct EmpiresLoadoutSpec
{
	int team;
	int classId;
	int sidearm;
	int primary;
	int grenade;
	int equipment;
};

constexpr int kEmpiresCommanderMoveType = 1;
constexpr float kEmpiresGrenadierMortarMinRange = 900.0f;
constexpr float kEmpiresGrenadierMortarMaxRange = 3000.0f;

inline const char* empiresBinocularClassName(const int team)
{
	if (team == EMP_TEAM_NF)
		return "weapon_emp_nf_binoculars";
	if (team == EMP_TEAM_BE)
		return "weapon_emp_imp_binoculars";
	return nullptr;
}

// Defined in bot_empires.cpp
bool EmpiresIsMapBuildableClass(const char* className);
Vector EmpiresBuildingWorldPos(edict_t* building);
float EmpiresBuildingDistance2D(edict_t* building, const Vector& from);
bool BuildEmpiresSurfaceObb(edict_t* building, EmpiresEngineerSurface::BuildingObb& outObb,
	float& outBaseZ, EmpiresEngineerSurface::BuildingSurfaceKind& outKind);
bool HasActiveVehicleInBuildingLane(EmpiresEngineerSurface::BuildingSurfaceKind kind,
	const EmpiresEngineerSurface::BuildingObb& obb);
bool readEmpiresEntityVectorProperty(edict_t* pEdict, const char* propertyName, Vector& value);
int ReadEmpiresCommandTargetIndex(edict_t* pEdict);

extern RCBotEmpiresSquadRuntime::Adapter g_empireSquadRuntimeShadow;
extern RCBotSquadOrder::SquadIdentityTracker g_empireSquadMoveIdentityTracker;
extern RCBotSquadOrder::SquadMoveRecipient g_empireSquadMoveRecipient;

bool StartEmpiresSquadSpatialNavigation(void*,
	const RCBotSquadOrder::NavigationIntentRequest& request,
	std::uint64_t* requestToken);
void CancelEmpiresSquadSpatialNavigation(void*,
	const RCBotSquadOrder::NavigationIntentRequest& request,
	const std::uint64_t requestToken);

// Defined in bot_empires_squad.cpp
void clearEmpiresSquadGoals();

// Defined in bot_empires_spawn.cpp
const EmpiresLoadoutSpec* findEmpiresNormalLoadout(const int team, const int classId, const int variantSeed = 0);
