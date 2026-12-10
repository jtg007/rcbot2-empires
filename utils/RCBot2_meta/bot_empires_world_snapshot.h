#ifndef __RCBOT_EMPIRES_WORLD_SNAPSHOT_H__
#define __RCBOT_EMPIRES_WORLD_SNAPSHOT_H__

#include "bot_empires_perf_cache.h"
#include "mathlib/vector.h"
#include <cstdint>
#include <vector>

struct edict_t;
class IHandleEntity;

namespace EmpiresPropCache
{
	// O(1) immutable SendProp / DataMap offset cache (100% equivalent to uncached SendTable/DataMap lookups).
	bool ReadEntityInt(const edict_t* edict, const char* propName, int& outValue);
	bool ReadEntityBool(const edict_t* edict, const char* propName, bool& outValue);
	bool ReadEntityFloat(const edict_t* edict, const char* propName, float& outValue);
	bool ReadEntityVector(const edict_t* edict, const char* propName, Vector& outValue);
	bool WriteEntityInt(const edict_t* edict, const char* propName, int value);
	bool ReadEntityHandle(const edict_t* edict, const char* propName, int element, int& outEntityIndex);
	bool ReadPlayerInt(const edict_t* edict, const char* propName, int& outValue);
	bool ReadPlayerFloat(const edict_t* edict, const char* propName, float& outValue);
	bool ReadPlayerBool(const edict_t* edict, const char* propName, bool& outValue);
	bool ReadPlayerClass(const edict_t* edict, int& outClassId, bool& outDesired, bool& outDesiredKnown,
		const char*& outPropName);
	int ReadCommandTargetIndex(const edict_t* edict);
	bool ReadCommandTargetElement0(const edict_t* edict, int& outValue);
	void Reset();
}

struct EmpiresSnapshotBuilding
{
	int entIndex = 0;
	int serial = 0;
	edict_t* edict = nullptr;
	IHandleEntity* handle = nullptr;
	const char* className = nullptr;
	int team = -1;
	int health = 0;
	int maxHealth = 0;
	bool fullyBuilt = false;
	bool solid = false;
	int solidFlags = 0;
	bool isRefinery = false;
	bool isBarracks = false;
	bool isTurret = false;
	bool isMlTurret = false;
	bool isVehicleFactory = false;
	bool isRepairPad = false;
	bool isRadar = false;
	bool isArmory = false;
	Vector origin = Vector(0.0f, 0.0f, 0.0f);
	Vector worldMins = Vector(0.0f, 0.0f, 0.0f);
	Vector worldMaxs = Vector(0.0f, 0.0f, 0.0f);
};

struct EmpiresSnapshotWall
{
	int entIndex = 0;
	int serial = 0;
	edict_t* edict = nullptr;
	IHandleEntity* handle = nullptr;
	const char* className = nullptr;
	int team = -1;
	int health = 0;
	int maxHealth = 0;
	bool isMapWall = false;
	bool isMapBrush = false;
	bool isBuiltMapWall = false;
	bool fullyBuilt = false;
	bool noDraw = false;
	bool solid = false;
	int solidFlags = 0;
	float height = 0.0f;
	char targetName[64] = {};
	Vector origin = Vector(0.0f, 0.0f, 0.0f);
	Vector worldMins = Vector(0.0f, 0.0f, 0.0f);
	Vector worldMaxs = Vector(0.0f, 0.0f, 0.0f);
};

struct EmpiresSnapshotSensor
{
	int entIndex = 0;
	int serial = 0;
	edict_t* edict = nullptr;
	const char* className = nullptr;
	int team = -1;
	int health = 0;
	bool isRadar = false;
	Vector origin = Vector(0.0f, 0.0f, 0.0f);
};

struct EmpiresSnapshotVehicle
{
	int entIndex = 0;
	int serial = 0;
	edict_t* edict = nullptr;
	IHandleEntity* handle = nullptr;
	const char* className = nullptr;
	int team = -1;
	int chassis = -1;
	bool isCV = false;
	bool alive = false;
	bool isWreck = false;
	int carcassHealth = 0;
	int health = 0;
	int maxHealth = 0;
	int driverClient = -1;
	bool hasLivingOccupant = false;
	bool solid = false;
	int solidFlags = 0;
	Vector origin = Vector(0.0f, 0.0f, 0.0f);
	Vector worldMins = Vector(0.0f, 0.0f, 0.0f);
	Vector worldMaxs = Vector(0.0f, 0.0f, 0.0f);
};

struct EmpiresSnapshotPoint
{
	int entIndex = 0;
	int serial = 0;
	edict_t* edict = nullptr;
	const char* className = nullptr;
	int team = -1;
	Vector origin = Vector(0.0f, 0.0f, 0.0f);
};

struct EmpiresSnapshotBox
{
	int entIndex = 0;
	int serial = 0;
	edict_t* edict = nullptr;
	IHandleEntity* handle = nullptr;
	const char* className = nullptr;
	int solidFlags = 0;
	Vector origin = Vector(0.0f, 0.0f, 0.0f);
	Vector worldMins = Vector(0.0f, 0.0f, 0.0f);
	Vector worldMaxs = Vector(0.0f, 0.0f, 0.0f);
};

struct EmpiresSnapshotPlayer
{
	int clientIndex = 0;
	int userId = -1;
	edict_t* edict = nullptr;
	bool connected = false;
	bool alive = false;
	bool fake = false;
	bool observer = false;
	bool inVehicle = false;
	int team = -1;
	int health = 0;
	int classId = -1;
	int squad = -1;
	int squadPosition = -1;
	bool squadLeader = false;
	bool squadLeaderKnown = false;
	int commandType = 0;
	bool commandTypeKnown = false;
	Vector commandLocation = Vector(0.0f, 0.0f, 0.0f);
	bool commandLocationKnown = false;
	Vector origin = Vector(0.0f, 0.0f, 0.0f);
	Vector velocity = Vector(0.0f, 0.0f, 0.0f);
};

struct EmpiresWorldSnapshot
{
	int tickCount = -1;
	std::vector<EmpiresSnapshotBuilding> buildings;
	std::vector<EmpiresSnapshotWall> walls;
	std::vector<EmpiresSnapshotSensor> sensors;
	std::vector<EmpiresSnapshotPoint> resources;
	std::vector<EmpiresSnapshotPoint> capPoints;
	std::vector<EmpiresSnapshotVehicle> vehicles;
	std::vector<EmpiresSnapshotPoint> crates;
	std::vector<EmpiresSnapshotBox> physboxes;
	std::vector<EmpiresSnapshotBox> propDynamics;
	std::vector<EmpiresSnapshotBox> vehicleClips;
	std::vector<EmpiresSnapshotBox> movableGates;
	std::vector<EmpiresSnapshotPlayer> players;
};

const EmpiresWorldSnapshot& GetEmpiresWorldSnapshot();
void EmpiresWorldSnapshotLevelReset();

// Global per-tick heavy frame budget (rcbot_empires_frame_heavy_budget_us).
void EmpiresHeavyBudgetBeginTick();
bool EmpiresHeavyBudgetCanStart(bool urgent = false, float straightDist = 1.0e9f);
void EmpiresHeavyBudgetConsume(long long us);

#endif // __RCBOT_EMPIRES_WORLD_SNAPSHOT_H__
