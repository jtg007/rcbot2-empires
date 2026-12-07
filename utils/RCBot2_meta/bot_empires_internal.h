#pragma once
// Constants and pure helpers shared by the bot_empires*.cpp files.
// Stateless only: each TU gets its own copy.
// Include after the other bot_empires.cpp includes.

#include <cstring>

int EmpiresVehicleReadInt(const CBotEmpires* bot, const edict_t* e, const char* prop, int fallback);

namespace
{
	inline float Dist2D(const Vector& a, const Vector& b)
	{
		return (a - b).Length2D();
	}

	inline bool IsClass(const edict_t* e, const char* name)
	{
		return e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
			std::strcmp(e->GetClassName(), name) == 0;
	}

	inline bool IsApcChassis(const int chassis)
	{
		return chassis == 1 || chassis == 9;
	}

	inline bool IsCommanderChassis(const int chassis)
	{
		return chassis >= 14 && chassis <= 16;
	}

	inline int Serial(const edict_t* e)
	{
		return static_cast<int>(e->m_NetworkSerialNumber);
	}

	inline bool BuildingTeam(const CBotEmpires* reader, edict_t* e, const char* cls, int& team)
	{
		team = EmpiresVehicleReadInt(reader, e, "m_iTeamNum", -1);
		if (team == EMP_TEAM_NF || team == EMP_TEAM_BE)
			return true;
		team = std::strncmp(cls, "emp_building_nf_", 16) == 0 ? EMP_TEAM_NF :
			(std::strncmp(cls, "emp_building_imp_", 17) == 0 ? EMP_TEAM_BE : -1);
		return team > 0;
	}

	const char* lifeStateName(const int state)
	{
		switch (state)
		{
		case LIFE_ALIVE:
			return "LIFE_ALIVE";
		case LIFE_DYING:
			return "LIFE_DYING";
		case LIFE_DEAD:
			return "LIFE_DEAD";
		case LIFE_RESPAWNABLE:
			return "LIFE_RESPAWNABLE";
		case LIFE_DISCARDBODY:
			return "LIFE_DISCARDBODY";
		}

		return "LIFE_UNKNOWN";
	}

	enum class EmpiresPlayerObservation
	{
		UNKNOWN = -1,
		EMPTY = 0,
		SELF,
		FRIENDLY,
		ENEMY,
		UNASSIGNED,
		SPECTATOR,
		DEAD
	};

	const char* empiresPlayerObservationName(const int observation)
	{
		switch (static_cast<EmpiresPlayerObservation>(observation))
		{
		case EmpiresPlayerObservation::UNKNOWN:
			return "UNKNOWN";
		case EmpiresPlayerObservation::EMPTY:
			return "EMPTY";
		case EmpiresPlayerObservation::SELF:
			return "SELF";
		case EmpiresPlayerObservation::FRIENDLY:
			return "FRIENDLY";
		case EmpiresPlayerObservation::ENEMY:
			return "ENEMY";
		case EmpiresPlayerObservation::UNASSIGNED:
			return "UNASSIGNED";
		case EmpiresPlayerObservation::SPECTATOR:
			return "SPECTATOR";
		case EmpiresPlayerObservation::DEAD:
			return "DEAD";
		}

		return "UNKNOWN";
	}

constexpr float kNormalSpawnSelectionTimeout = 4.0f;
constexpr float kNormalSpawnReadinessTimeout = 20.0f;
// Clients sit in LIFE_RESPAWNABLE for about three seconds before the attack
// edge confirms the spawn; keep that server-side settling interval.
constexpr float kNormalSpawnConfirmDelaySeconds = 3.0f;
constexpr float kNormalSpawnResultTimeout = 4.0f;
}
