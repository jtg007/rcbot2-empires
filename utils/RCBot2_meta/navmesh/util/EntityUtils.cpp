/*
 * EntityUtils.cpp
 *
 *  Created on: Apr 15, 2017
 */

#include "EntityUtils.h"

#include "BasePlayer.h"
#include "../../bot_empires_doors.h"
#include <eiface.h>
#include <iplayerinfo.h>
#include <worldsize.h>

extern IVEngineServer *engine;
extern CGlobalVars *gpGlobals;

namespace
{
bool IsTriggerBrokenBreakableEntity(edict_t* entity)
{
	if (entity == nullptr || entity->IsFree() || engine == nullptr)
		return false;
	const char* entitiesText = engine->GetMapEntitiesString();
	if (entitiesText == nullptr || entitiesText[0] == '\0')
		return false;

	static std::string s_cachedMap;
	static const char* s_cachedPtr = nullptr;
	static std::vector<EmpiresDoors::TriggerBrokenBreakable> s_cached;
	const char* curMap = (gpGlobals != nullptr) ? gpGlobals->mapname.ToCStr() : "";
	if (curMap == nullptr)
		curMap = "";
	if (s_cachedPtr != entitiesText || s_cachedMap != curMap)
	{
		s_cachedMap = curMap;
		s_cachedPtr = entitiesText;
		s_cached = EmpiresDoors::ParseTriggerBrokenBreakables(entitiesText);
	}
	if (s_cached.empty())
		return false;

	IServerEntity* se = entity->GetIServerEntity();
	const char* model = se != nullptr ? se->GetModelName().ToCStr() : nullptr;
	ICollideable* col = entity->GetCollideable();
	for (const EmpiresDoors::TriggerBrokenBreakable& b : s_cached)
	{
		if (model != nullptr && !b.model.empty() && b.model == model)
			return true;
		if (col != nullptr && b.hasOrigin)
		{
			const Vector org = col->GetCollisionOrigin();
			const float dx = org.x - b.origin[0];
			const float dy = org.y - b.origin[1];
			const float dz = org.z - b.origin[2];
			if (dx * dx + dy * dy + dz * dz <= 4.0f)
				return true;
		}
	}
	return false;
}
}

template<typename Func>
void forAllEntities(const Func& func,
		int startIndex = gpGlobals->maxClients + 1) {
	for (int i = startIndex; i < gpGlobals->maxEntities; i++) {
		edict_t *ent = engine->PEntityOfEntIndex(i);
		if (ent != nullptr && !ent->IsFree()) {
			func(ent);
		}
	}
}

template<typename Func>
void findEntWithName(const char* name, const Func& match,
		CUtlLinkedList<edict_t*>& result) {
	forAllEntities([match, name, &result](edict_t* ent) -> void {
		if (!ent->IsFree() && ent->GetNetworkable() != nullptr
				&& (name == ent->GetClassName() || match(name, ent->GetClassName()))) {
			result.AddToTail(ent);
		}
	});
}

void findEntWithMatchingName(const char* name,
		CUtlLinkedList<edict_t*>& result) {
	findEntWithName(name,
			[name, &result] (const char* targetName, const char* className) -> bool {
				return Q_strcmp(className, targetName) == 0;
			}, result);
}

void findEntWithPatternInName(const char* name,
		CUtlLinkedList<edict_t*>& result) {
	findEntWithName(name,
			[name, &result] (const char* targetName, const char* className) -> bool {
				return CUtlString(className).MatchesPattern(targetName);
			}, result);
}

edict_t * findNearestEntity(const CUtlLinkedList<edict_t*>& ent,
		const Vector& pos, float maxRadius) {
	float mindist = pow(maxRadius, 2);
	edict_t* ret = nullptr;
	if (mindist == 0) {
		mindist = MAX_TRACE_LENGTH * MAX_TRACE_LENGTH;
	}
	FOR_EACH_LL(ent, i)
	{
		if (ent[i]->IsFree()) {
			continue;
		}
		float dist = (pos - ent[i]->GetIServerEntity()->GetCollideable()->GetCollisionOrigin()).LengthSqr();
		if (dist < mindist) {
			mindist = dist;
			ret = ent[i];
		}
	}
	return ret;
}

bool FClassnameIs(edict_t *pEntity, const char *szClassname) {
	Assert(pEntity);
	castable_string_t className(pEntity->GetClassName());
	return IDENT_STRINGS(className, szClassname)
			|| CUtlString(className.ToCStr()).MatchesPattern(szClassname);
}

bool isBreakable(edict_t* target) {
	BaseEntity obj(target);
	const char* model = target->GetIServerEntity()->GetModelName().ToCStr();
	return !(*obj.getFlags() & FL_WORLDBRUSH)
			&& (model[13] != 'c' || model[17] != 'o' || model[20] != 'd'
					|| model[28] != 'e') // explosive
			&& *obj.getHealth() < 1000 && *obj.getHealth() > 0;
}

/**
 * Return true if given entity can be ignored when moving
 */
bool IsEntityWalkable(edict_t *entity, unsigned int flags) {
	extern ConVar nav_solid_props;
	if (FClassnameIs(entity, "worldspawn") || FClassnameIs(entity, "player"))
		return false;
	// if we hit a door, assume its walkable because it will open when we touch it
	if (FClassnameIs(entity, "func_door*")) {
#ifdef PROBLEMATIC	// cp_dustbowl doors dont open by touch - they use surrounding triggers
		if ( !entity->HasSpawnFlags( SF_DOOR_PTOUCH ) )
		{
			// this door is not opened by touching it, if it is closed, the area is blocked
			CBaseDoor *door = (CBaseDoor *)entity;
			return door->m_toggle_state == TS_AT_TOP;
		}
#endif // _DEBUG

		return (flags & WALK_THRU_FUNC_DOORS);
	}
	if (FClassnameIs(entity, "prop_door*")) {
		return (flags & WALK_THRU_PROP_DOORS);
	}
	// RCBot2: gates that slide (emp_dmz_b1 door_tunnel*, door_center_*; opened by map logic,
	// e.g. player count). Generate the way behind them; routing blocks them while they are shut.
	if (FClassnameIs(entity, "func_movelinear")) {
		return (flags & WALK_THRU_FUNC_DOORS);
	}
	// if we hit a clip brush, ignore it if it is not BRUSHSOLID_ALWAYS
	if (FClassnameIs(entity, "func_brush")) {
		switch ( entity->GetCollideable()->GetSolidFlags( ))
				{
				case BRUSHSOLID_ALWAYS:
					return false;
				case BRUSHSOLID_NEVER:
					return true;
				case BRUSHSOLID_TOGGLE:
					return (flags & WALK_THRU_TOGGLE_BRUSHES) != 0;
				}
	}
	if (FClassnameIs(entity, "func_breakable") || FClassnameIs(entity, "func_breakable_surf")) {
		if (!(flags & WALK_THRU_BREAKABLES))
			return false;

		const int* health = BaseEntity(entity).getHealth();
		if (health != nullptr && *health > 0)
			return true;
		return IsTriggerBrokenBreakableEntity(entity);
	}

	return FClassnameIs( entity, "func_playerinfected_clip" )
			|| (nav_solid_props.GetBool() && FClassnameIs( entity, "prop_*" ));
}

edict_t* UTIL_GetListenServerEnt() {
	// no "local player" if this is a dedicated server or a single player game
	if (engine->IsDedicatedServer()) {
		Assert(!"UTIL_GetListenServerHost");
		Warning(
				"UTIL_GetListenServerHost() called from a dedicated server or single-player game.\n");
		return NULL;
	}
	return engine->PEntityOfEntIndex(1);
}

IPlayerInfo *UTIL_GetListenServerHost(void) {
	edict_t *ent = UTIL_GetListenServerEnt();
	extern IPlayerInfoManager* playerinfomanager;
	return ent == nullptr ? nullptr : playerinfomanager->GetPlayerInfo(ent);
}
