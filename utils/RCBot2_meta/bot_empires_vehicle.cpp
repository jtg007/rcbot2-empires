// Empires vehicles: buy, enter, drive, fight, run over, Bill Nye.
// Game facts (inputs, purchase commands, chassis/engine indices, stun grenade):
// reverse-engineering/notes/vehicle-driving.md.

#include "bot_empires_vehicle_internal.h"

using namespace EmpiresVehicleInternal;

int g_exitBlockUserId = -1; // test-only, rcbotd empires_test_exit_block (bot_commands.cpp); 0 = first APC driver
int g_exitBlockSpawnUserId = -1; // the bot respawned by the passenger test skips the APC yield once
bool g_exitBlockPassenger = false; // ... passenger: a teammate respawns into the boxed vehicle

namespace EmpiresVehicleInternal
{
ConVar rcbot_empires_vehicle_turn_test("rcbot_empires_vehicle_turn_test", "0", 0,
	"Debug purchases only: 1 normal turn, 2 handbrake pulse, 3 coast straight, 4 brake straight");
ConVar rcbot_empires_apc_cover_park("rcbot_empires_apc_cover_park", "1", 0,
	"8.4: a spawn APC without a contested flag parks out of sight 1000-2300 HU before the nearest enemy building (1000-1800 HU at flags; else enemy CV) instead of driving into it");
ConVar rcbot_empires_apc_route_stage("rcbot_empires_apc_route_stage", "1", 0,
	"Spawn APC without a hidden spot: when the straight line back from the enemy building misses the navmesh, stage 2500-4500 HU before the end of its own vehicle route instead of holding at the base (2 = tests: route only, skip the straight line)");
ConVar rcbot_empires_vehicle_spread_wait("rcbot_empires_vehicle_spread_wait", "1", 0,
	"Each vehicle claims its front support / APC park / staging spot; other vehicles of the team skip spots "
	"within 500 HU of a claim (DMZ human test 27.11.: two tanks got the same front spot and wedged)");
ConVar rcbot_empires_apc_retreat_hull("rcbot_empires_apc_retreat_hull", "0.6", 0,
	"5.14a: a spawn APC retreats to the repair pad below this hull share (tanks 0.4); it also leaves a park spot "
	"where it lost 15 % of hull+armor within 15 s, and never drives into a fight like a tank");
ConVar rcbot_empires_vehicle_missiles("rcbot_empires_vehicle_missiles", "1", 0,
	"3.10f: tanks buy the Standard Missile Launcher (fire group 1 only); the driver selects group 1 "
	"(cannon+missile+MG) against vehicles and buildings and group 2 (cannon+MG) otherwise");
ConVar rcbot_empires_vehicle_cannon_eye("rcbot_empires_vehicle_cannon_eye", "1", 0,
	"3.21a: aim turret weapons from the cannon pivot (all weapons converge on the cannon axis); 0 = hull origin + 90");
ConVar rcbot_empires_vehicle_turret_align("rcbot_empires_vehicle_turret_align", "1", 0,
	"3.21a: fire once the turret yaw is within 8 deg (MG on infantry) or 12 deg (cannon) of the target and the aim is older than 0.4 s, else after 2.5 s with a stall-escalate who=vehicle-aim line; chassis without a rotatable turret keep the 1.2 s delay. 0 = always 1.2 s");
ConVar rcbot_empires_vehicle_pitch_limit("rcbot_empires_vehicle_pitch_limit", "1", 0,
	"3.21a: hold fire while the game clamps the cannon pitch (target below the chassis minimum range) and back off");
ConVar rcbot_empires_vehicle_keep_route("rcbot_empires_vehicle_keep_route", "1", 0,
	"Vehicles: when replanning finds no path to the same goal, keep driving the last route instead of straight at the goal");
ConVar rcbot_empires_vehicle_ctx_ground_slopes("rcbot_empires_vehicle_ctx_ground_slopes", "1", 0,
	"9.8: context steering and its passage scan treat level-trace hits on drivable ground (normal z >= 0.7) as free; 0 = a rising slope counts as a wall");
ConVar rcbot_empires_vehicle_steep_ground("rcbot_empires_vehicle_steep_ground", "1", 0,
	"Vehicle heading/rear checks (SafeHeading: driving, back-turn, edge hold): world ground below the vehicle steeper than about 37 deg (normal z < 0.8) is no safe ground (uphill faces still count); a back-turn reversed onto the slope above the Palmbay north cliff and slid down (20261205-152016); 0 = any ground counts");
ConVar rcbot_empires_vehicle_slope_ground("rcbot_empires_vehicle_slope_ground", "1", 0,
	"Heading check: ground rising more than 80 HU within the look-ahead counts as ground when a drivable surface (normal z >= 0.7, rise <= 0.7 x distance) is found; 0 = rising slope reads as a drop");
ConVar rcbot_empires_vehicle_push_free("rcbot_empires_vehicle_push_free", "1", 0,
	"Stuck vehicle keeps full throttle for 3 s first, then reverses up to 200 HU; also detects a blocked turn on the spot and endless back-turns. 0 = legacy 1.5 s reverse");
ConVar rcbot_empires_vehicle_route_stall("rcbot_empires_vehicle_route_stall", "1", 0,
	"Route drive without 150 HU less remaining route or goal distance (or 20 deg less heading error) in 10 s counts as stuck (reverse, block edge, replan, escalate) even while the vehicle rocks or turns above the stuck speed");
ConVar rcbot_empires_vehicle_crate_reach("rcbot_empires_vehicle_crate_reach", "1", 0,
	"Ammo trip: a crate whose vehicle route ends more than 850 HU from it (or has none) is skipped for the rest of the trip");
ConVar rcbot_empires_vehicle_hold_brake("rcbot_empires_vehicle_hold_brake", "1", 0,
	"Vehicle holding at a stand (front, park, staging): brake to 250 u/s on the last arrive+500 HU, stop actively inside, handbrake below 120 u/s; 0 = coast and roll");
ConVar rcbot_empires_vehicle_edge_handbrake("rcbot_empires_vehicle_edge_handbrake", "1", 0,
	"Vehicle still rolling forward toward a drop while it wants to stop or reverse (factory exit, back-turn): pull the handbrake until slow; reverse is locked for a while after the factory spawn (palmbay 20261205-133034: vehicles rolled off the cliff east of the NF factory); 0 = reverse throttle only");
ConVar rcbot_empires_cv_no_path_stop("rcbot_empires_cv_no_path_stop", "1", 0,
	"9.8: a commander CV drive with no vehicle path (and no last route to keep) ends with reason=no-path instead of driving straight at the goal across slopes and shore");
ConVar rcbot_empires_vehicle_deep_water("rcbot_empires_vehicle_deep_water", "1", 0,
	"Vehicles: steering edge checks treat water deeper than the vehicle can ford as a drop");
ConVar rcbot_empires_vehicle_hold("rcbot_empires_vehicle_hold", "0", 0,
	"Test only: bought vehicles wait in place (fire at targets) until set to 0, for a fair start of both teams");
ConVar rcbot_empires_vehicle_shell_trace("rcbot_empires_vehicle_shell_trace", "0", 0,
	"Diagnosis: log where cannon shells/missiles end while a driver bot has a target");
ConVar rcbot_empires_vehicle_curve_speed("rcbot_empires_vehicle_curve_speed", "1", 0,
	"Anticipatory curve speed along the route for all chassis (arc-length Menger curvature with polyline smoothing); 0 = off");
ConVar rcbot_empires_vehicle_cruise_boost("rcbot_empires_vehicle_cruise_boost", "1", 0,
	"Wave 4: apply vehicle boost (IN_SPEED) on long, obstacle-free, aligned straights for chassis with boost/torqueboost (0 = off)");
ConVar rcbot_empires_vehicle_path_precision("rcbot_empires_vehicle_path_precision", "1", 0,
	"Two-stage coast/proportional curve braking, chassis-graded brake decel and heading-error speed cap, "
	"tighter coast band at passages/precise points, and context-steer reset on reverse (1 = enabled, 0 = legacy)");
ConVar rcbot_empires_vehicle_maneuvers("rcbot_empires_vehicle_maneuvers", "0", 0,
	"Experimental local maneuver selection for NF Light and BE AFV on ordinary routes");
ConVar rcbot_empires_vehicle_context_steer("rcbot_empires_vehicle_context_steer", "1", 0,
	"Context steering on routes: 16 directions scored by route interest and hull-width traces (walls, buildings); "
	"in front of a tight passage follow its axis and slow down until lined up; only at tight passages. 0 = off");
ConVar rcbot_empires_vehicle_maneuver_budget("rcbot_empires_vehicle_maneuver_budget", "2", 0,
	"Local maneuver evaluations per server tick for all vehicles together (others wait a tick)");
ConVar rcbot_empires_vehicle_arena_mode("rcbot_empires_vehicle_arena_mode", "-1", 0,
	"TODO 56: All-bot vehicle buying mode on commanderless Vehicle Factory maps (e.g. emp_vehicletraining_2013): -1 = auto (excludes escort/as_ maps), 0 = off, 1 = force on");
ConVar rcbot_empires_vehicle_control_v2("rcbot_empires_vehicle_control_v2", "1", 0,
	"Openpilot-inspired VPhysics vehicle controller: curvature feedforward, yaw-rate/slip PD damping, "
	"SteeringRest fast-center snap, 3D hull roll/pitch compensation, online yaw/brake adaptation, "
	"column time-gap following, and wheeled rolling-arc/K-turn arbitration (0 = legacy)");
ConVar rcbot_empires_vehicle_flag_capture("rcbot_empires_vehicle_flag_capture", "1", 0,
	"Vehicles drive onto vehicle-reachable capture points when friendly infantry on foot cannot satisfy "
	"playersRequired (e.g. emp_vehicletraining_2013), up to a bounded capturer quota while extra tanks "
	"hold overwatch, and hold inside the zone when already touching an uncaptured flag (0 = always hold 1200 HU outside)");

// Float send prop of the entity's own server class (readEmpiresFloatProperty
// looks only in CEmpPlayer, so vehicle health and heat never read).
float* EntityFloatProp(const edict_t* e, const char* name)
{
	edict_t* edict = const_cast<edict_t*>(e);
	if (edict == nullptr || edict->IsFree() || edict->GetUnknown() == nullptr)
		return nullptr;
	IServerNetworkable* net = edict->GetUnknown()->GetNetworkable();
	ServerClass* cls = net != nullptr ? net->GetServerClass() : nullptr;
	if (cls == nullptr || cls->m_pTable == nullptr)
		return nullptr;
	SendProp* prop = UTIL_FindSendProp(cls->m_pTable, name);
	unsigned offset = 0;
	if (prop == nullptr || prop->GetType() != DPT_Float ||
		!UTIL_FindSendPropInfo(cls, name, &offset) || offset == 0)
		return nullptr;
	CClassInterfaceValue value(cls->m_pNetworkName, name, 0);
	value.findOffset();
	return value.getFloatPointer(edict);
}

bool ReadEntityFloat(const edict_t* e, const char* name, float& out)
{
	const float* p = EntityFloatProp(e, name);
	if (p == nullptr)
		return false;
	out = *p;
	return true;
}

// Vehicle health as the game uses it: CBaseEntity::m_iHealth (+0xf8), read by
// GetHealth() in CEmpTank::DoRepairs and the engineer kit. m_flTotalHealth is
// a different value. Send prop if the class has one, else the field offset.
int* VehicleHealthField(const edict_t* e)
{
	edict_t* edict = const_cast<edict_t*>(e);
	if (edict == nullptr || edict->IsFree() || edict->GetUnknown() == nullptr)
		return nullptr;
	IServerNetworkable* net = edict->GetUnknown()->GetNetworkable();
	ServerClass* cls = net != nullptr ? net->GetServerClass() : nullptr;
	if (cls != nullptr && cls->m_pTable != nullptr)
	{
		SendProp* prop = UTIL_FindSendProp(cls->m_pTable, "m_iHealth");
		unsigned offset = 0;
		if (prop != nullptr && prop->GetType() == DPT_Int &&
			UTIL_FindSendPropInfo(cls, "m_iHealth", &offset) && offset != 0)
		{
			CClassInterfaceValue value(cls->m_pNetworkName, "m_iHealth", 0);
			value.findOffset();
			if (int* p = value.getIntPointer(edict))
				return p;
		}
	}
	if (!EmpiresBinaryOffsetsTrusted())
		return nullptr;
	CBaseEntity* base = edict->GetUnknown()->GetBaseEntity();
	return base != nullptr ? reinterpret_cast<int*>(reinterpret_cast<char*>(base) + 0xf8) : nullptr;
}

bool ReadVehicleHealth(const edict_t* e, float& out)
{
	const int* p = VehicleHealthField(e);
	if (p == nullptr)
		return false;
	out = static_cast<float>(*p);
	return true;
}

bool ReadVehicleMaxHealth(const edict_t* e, float& out)
{
	edict_t* edict = const_cast<edict_t*>(e);
	if (edict == nullptr || edict->IsFree() || edict->GetUnknown() == nullptr)
		return false;
	CBaseEntity* base = edict->GetUnknown()->GetBaseEntity();
	const datamap_t* map = base != nullptr ? CBaseEntity_GetDataDescMap(base) : nullptr;
	const unsigned offset = map != nullptr ? UTIL_FindInDataMap(map, "m_iMaxHealth") : 0;
	if (offset == 0)
		return false;
	const int maxHp = *reinterpret_cast<const int*>(reinterpret_cast<const char*>(base) + offset);
	if (maxHp <= 0)
		return false;
	out = static_cast<float>(maxHp);
	return true;
}

// Armor per side (DT_EmpTank::m_flVehicleArmor float[4] at +0xfe4, m_iArmorInches int[4]
// at +0x1004, m_iMaxArmorHealth at +0x1024). Side order as emp_vehicle_armor_levels:
// front, rear, left, right. Returns nullptr without an armored CEmpTank.
float* VehicleArmorSides(const edict_t* e)
{
	edict_t* edict = const_cast<edict_t*>(e);
	if (edict == nullptr || edict->IsFree() || edict->GetUnknown() == nullptr ||
		edict->GetClassName() == nullptr)
		return nullptr;
	const char* cls = edict->GetClassName();
	if (std::strcmp(cls, "emp_vehicle") != 0 &&
		std::strcmp(cls, "emp_nf_commander") != 0 &&
		std::strcmp(cls, "emp_imp_commander") != 0)
		return nullptr;
	return static_cast<float*>(EmpiresFindEntityPropPtr(edict, "m_flVehicleArmor", 0xfe4u));
}

int ReadArmorSide(const edict_t* e, int side)
{
	const float* sides = VehicleArmorSides(e);
	return sides != nullptr && side >= 0 && side < 4 ? static_cast<int>(sides[side]) : -1;
}

// Wave 8 (server_srv.so CEmpTank::HealArmorSide 0x68ef9e..0x68f00e):
// DT_EmpTank stores plate count per side in m_iArmorInches[4] (+0x1004 / max +0x1014) and
// HP per single plate in m_iMaxArmorHealth (+0x1024). True max armor on side k = plates[k] * plateHp.
int ReadArmorPlatesSide(const edict_t* e, int side)
{
	edict_t* mutE = const_cast<edict_t*>(e);
	if (mutE == nullptr || mutE->IsFree() || side < 0 || side >= 4 || mutE->GetUnknown() == nullptr ||
		mutE->GetNetworkable() == nullptr)
		return -1;
	const char* cls = mutE->GetClassName();
	if (cls == nullptr || (std::strcmp(cls, "emp_vehicle") != 0 &&
		std::strcmp(cls, "emp_nf_commander") != 0 && std::strcmp(cls, "emp_imp_commander") != 0))
		return -1;
	CBaseEntity* base = mutE->GetUnknown()->GetBaseEntity();
	ServerClass* sc = mutE->GetNetworkable()->GetServerClass();
	if (base == nullptr || sc == nullptr)
		return -1;
	static const ServerClass* s_cachedClass = nullptr;
	static unsigned int s_platesOffset = 0;
	if (sc != s_cachedClass)
	{
		s_cachedClass = sc;
		s_platesOffset = 0;
		if (!UTIL_FindSendPropInfo(sc, "m_iArmorInchesMax", &s_platesOffset))
			if (!UTIL_FindSendPropInfo(sc, "m_iArmorInches", &s_platesOffset))
				s_platesOffset = 0;
	}
	int plates = -1;
	if (s_platesOffset != 0)
		plates = reinterpret_cast<const int*>(reinterpret_cast<const char*>(base) + s_platesOffset)[side];
	else if (EmpiresBinaryOffsetsTrusted())
		plates = reinterpret_cast<const int*>(reinterpret_cast<const char*>(base) + 0x1014)[side];
	if (plates <= 0 && (std::strcmp(cls, "emp_nf_commander") == 0 || std::strcmp(cls, "emp_imp_commander") == 0))
		return 4;
	return plates;
}

int ReadMaxArmorSide(const CBotEmpires* bot, const edict_t* e, int side)
{
	const int plateHp = EmpiresVehicleReadInt(bot, e, "m_iMaxArmorHealth", 0);
	if (plateHp <= 0)
		return 0;
	const int plates = ReadArmorPlatesSide(e, side);
	if (plates > 0 && plates <= 12)
		return plates * plateHp;
	return plates == 0 ? 0 : plateHp;
}

// Wave 6: Human vehicle handover chat requests & 30-s post-handover ignore window.
struct VehicleHandoverRecord
{
	float requestUntil = 0.0f;
	float ignoreUntil = 0.0f;
};
VehicleHandoverRecord s_vehicleHandover[MAX_EDICTS];
// Wave 6: Per-team chassis privilege block timers (when a server plugin rejects a chassis).
float s_chassisPrivilegeBlockedUntil[4][16] = {};
} // namespace EmpiresVehicleInternal

void EmpiresRequestVehicleHandover(int vehicleEntIndex, int humanUserId, float now)
{
	(void)humanUserId;
	if (vehicleEntIndex <= 0 || vehicleEntIndex >= MAX_EDICTS)
		return;
	s_vehicleHandover[vehicleEntIndex].requestUntil = now + 8.0f;
}

bool EmpiresConsumeVehicleHandoverRequest(int vehicleEntIndex, float now)
{
	if (vehicleEntIndex <= 0 || vehicleEntIndex >= MAX_EDICTS)
		return false;
	if (now <= s_vehicleHandover[vehicleEntIndex].requestUntil)
	{
		s_vehicleHandover[vehicleEntIndex].requestUntil = 0.0f;
		return true;
	}
	return false;
}

bool EmpiresVehicleHandoverIgnored(int vehicleEntIndex, float now)
{
	return vehicleEntIndex > 0 && vehicleEntIndex < MAX_EDICTS &&
		now < s_vehicleHandover[vehicleEntIndex].ignoreUntil;
}

void EmpiresMarkVehicleHandoverIgnored(int vehicleEntIndex, float now)
{
	if (vehicleEntIndex > 0 && vehicleEntIndex < MAX_EDICTS)
		s_vehicleHandover[vehicleEntIndex].ignoreUntil = now + EmpiresHumanFeel::kHumanVehicleHandoverIgnoreSeconds;
}

namespace EmpiresVehicleInternal
{

// Wave 6 (fixed): Check native Commander Vehicle Factory restriction
// (emp_factory_restrict 0x64e7a0 -> emp_params::m_bTeamRestrictFactory[team - 2], offset 0x368).
// Never read emp_eng_restrict here: that entity is a map brush for engineer turret/wall limits!
bool IsVehicleFactoryRestrictedForTeam(int team)
{
	if ((team != 2 && team != 3) || engine == nullptr || gpGlobals == nullptr)
		return false;
	const int elem = team - 2;
	char childName[8] = {};
	snprintf(childName, sizeof(childName), "%03d", elem);
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr ||
			e->GetUnknown() == nullptr || e->GetNetworkable() == nullptr)
			continue;
		if (std::strcmp(e->GetClassName(), "emp_params") != 0)
			continue;
		ServerClass* sc = e->GetNetworkable()->GetServerClass();
		CBaseEntity* base = e->GetUnknown()->GetBaseEntity();
		if (base == nullptr)
			continue;
		if (sc != nullptr && sc->m_pTable != nullptr)
		{
			SendProp* prop = UTIL_FindSendProp(sc->m_pTable, "m_bTeamRestrictFactory");
			unsigned int offset = 0;
			if (prop != nullptr && UTIL_FindSendPropInfo(sc, "m_bTeamRestrictFactory", &offset) && offset != 0)
			{
				if (prop->GetType() == DPT_DataTable && prop->GetDataTable() != nullptr)
				{
					SendTable* tbl = prop->GetDataTable();
					if (elem < tbl->GetNumProps())
					{
						SendProp* child = tbl->GetProp(elem);
						if (child != nullptr && child->GetName() != nullptr &&
							std::strcmp(child->GetName(), childName) == 0 && child->GetOffset() >= 0)
						{
							return reinterpret_cast<const unsigned char*>(base)[offset + static_cast<unsigned int>(child->GetOffset())] != 0;
						}
					}
				}
				else if (prop->GetType() == DPT_Array && elem < prop->GetNumElements())
				{
					const unsigned int stride = prop->GetElementStride() > 0 ?
						static_cast<unsigned int>(prop->GetElementStride()) : 1u;
					return reinterpret_cast<const unsigned char*>(base)[offset + stride * static_cast<unsigned int>(elem)] != 0;
				}
			}
		}
		if (EmpiresBinaryOffsetsTrusted())
			return reinterpret_cast<const unsigned char*>(base)[0x368 + elem] != 0;
		return false;
	}
	return false;
}

unsigned int ActiveBlockedChassisMask(int team, float now)
{
	unsigned int mask = 0U;
	if (team < 0 || team >= 4)
		return mask;
	for (int ch = 0; ch < 16; ++ch)
		if (now < s_chassisPrivilegeBlockedUntil[team][ch])
			mask |= (1U << ch);
	return mask;
}




// Diagnostic for the factory purchase (raw offsets, trusted binary only): player +0x1454
// = factory handle (-1 cleared by CVehicleFactory::EndTouch 0x6a9ec2), factory +0x492 = built,
// +0x60c = curtime of the last successful CanBuild (0x6aa2f4).
// Probe filter: skips players, one entity and collision group 12 (vehicle physbox, which
// ShouldCollide(0,12) lets through, 0x3fd829) — what the game's purchase traces ignore.
class FactoryProbeFilter : public CTraceFilter
{
public:
	explicit FactoryProbeFilter(edict_t* skip) : m_skip(skip) {}
	bool ShouldHitEntity(IHandleEntity* handle, int) override
	{
		IServerUnknown* unknown = static_cast<IServerUnknown*>(handle);
		IServerNetworkable* networkable = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
		edict_t* edict = networkable != nullptr ? networkable->GetEdict() : nullptr;
		if (edict == nullptr)
			return true;
		const int index = engine->IndexOfEdict(edict);
		if (edict == m_skip || (index >= 1 && index <= gpGlobals->maxClients))
			return false;
		ICollideable* collide = unknown->GetCollideable();
		return collide == nullptr || collide->GetCollisionGroup() != 12;
	}
private:
	edict_t* m_skip;
};

const char* ProbeHitName(const trace_t& t)
{
	if (t.m_pEnt == nullptr)
		return "none";
	IServerNetworkable* n = reinterpret_cast<IServerUnknown*>(t.m_pEnt)->GetNetworkable();
	edict_t* e = n != nullptr ? n->GetEdict() : nullptr;
	return e != nullptr && e->GetClassName() != nullptr ? e->GetClassName() : "?";
}

// Player wages: portable DT_PlayerResource::m_flWages[slot] read, falling back to
// CEmpPlayer +0x12c8 on a trusted binary. -1 = unknown.
float EmpiresPlayerWages(edict_t* player)
{
	if (player == nullptr || player->IsFree() || engine == nullptr || gpGlobals == nullptr)
		return -1.0f;
	const int slot = engine->IndexOfEdict(player);
	if (slot >= 1 && slot <= gpGlobals->maxClients)
	{
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			if (std::strcmp(e->GetClassName(), "emp_player_manager") != 0 &&
				std::strcmp(e->GetClassName(), "player_manager") != 0)
				continue;
			const float* wagesArr = static_cast<const float*>(EmpiresFindEntityPropPtr(e, "m_flWages", 0u));
			if (wagesArr != nullptr)
			{
				const float w = wagesArr[slot];
				if (std::isfinite(w) && w >= 0.0f && w < 1.0e7f)
					return w;
			}
			break;
		}
	}
	if (!EmpiresBinaryOffsetsTrusted() || player->GetUnknown() == nullptr)
		return -1.0f;
	const char* p = reinterpret_cast<const char*>(player->GetUnknown()->GetBaseEntity());
	if (p == nullptr)
		return -1.0f;
	const float wages = *reinterpret_cast<const float*>(p + 0x12c8);
	return std::isfinite(wages) && wages >= 0.0f && wages < 1.0e7f ? wages : -1.0f;
}

// A human teammate asks for wages in chat ("wages" anywhere in the text, user 14.11.): every
// bot of his team with wages hands them over. With the servers' give plugin loaded (chat
// trigger !give <name> = console command sm_give) the bot uses it like a player would (portable);
// without it the wages are moved directly (player +0x12c8, Linux trusted binary only).
void HandleWagesChat(edict_t* speaker, const char* text, bool testBotSpeaker)
{
	if (speaker == nullptr || text == nullptr || (!testBotSpeaker && CBots::getBotPointer(speaker) != nullptr) ||
		CBotGlobals::getCurrentMod() == nullptr || CBotGlobals::getCurrentMod()->getBotType() != BOTTYPE_EMPIRES ||
		helpers == nullptr || playerinfomanager == nullptr)
		return;
	const bool givePlugin = g_pCVar != nullptr && g_pCVar->FindCommandBase("sm_give") != nullptr;
	if (!givePlugin && !EmpiresBinaryOffsetsTrusted())
		return;
	bool asked = false;
	for (const char* c = text; *c != '\0' && !asked; ++c)
		asked = std::tolower(static_cast<unsigned char>(c[0])) == 'w' && c[1] != '\0' &&
			std::tolower(static_cast<unsigned char>(c[1])) == 'a' && c[2] != '\0' &&
			std::tolower(static_cast<unsigned char>(c[2])) == 'g' && c[3] != '\0' &&
			std::tolower(static_cast<unsigned char>(c[3])) == 'e';
	if (!asked)
		return;
	const int team = CClassInterface::getTeam(speaker);
	IPlayerInfo* info = playerinfomanager->GetPlayerInfo(speaker);
	if ((team != 2 && team != 3) || info == nullptr || info->GetName() == nullptr)
		return;
	const int speakerId = engine->GetPlayerUserId(speaker);
	static float s_nextAllowed[RCBOT_MAXPLAYERS + 1] = {};
	const int speakerIndex = engine->IndexOfEdict(speaker);
	if (speakerIndex <= 0 || speakerIndex > RCBOT_MAXPLAYERS || (gpGlobals->curtime < s_nextAllowed[speakerIndex] &&
		s_nextAllowed[speakerIndex] - gpGlobals->curtime <= 10.0f)) // curtime restarts on a new map
		return;
	s_nextAllowed[speakerIndex] = gpGlobals->curtime + 10.0f;

	// SourceMod target by #userid: a plain name can match several players (expert 14.11.).
	char target[32];
	snprintf(target, sizeof(target), "#%d", speakerId);

	char* to = reinterpret_cast<char*>(speaker->GetUnknown() != nullptr ? speaker->GetUnknown()->GetBaseEntity() : nullptr);
	if (to == nullptr)
		return;
	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		CBot* bot = CBots::getBot(slot);
		edict_t* e = bot != nullptr && bot->inUse() ? bot->getEdict() : nullptr;
		if (e == nullptr || e == speaker || CClassInterface::getTeam(e) != team)
			continue;
		const float wages = EmpiresPlayerWages(e);
		if (wages < 1.0f)
			continue;
		if (givePlugin)
		{
			char command[96];
			snprintf(command, sizeof(command), "say !give %s\n", target);
			helpers->ClientCommand(e, command);
		}
		else
		{
			char* from = reinterpret_cast<char*>(e->GetUnknown()->GetBaseEntity());
			*reinterpret_cast<float*>(to + 0x12c8) += wages;
			*reinterpret_cast<float*>(from + 0x12c8) = 0.0f;
			e->m_fStateFlags |= FL_EDICT_CHANGED | FL_FULL_EDICT_CHANGED; // StateChanged() needs engine-only symbols
			speaker->m_fStateFlags |= FL_EDICT_CHANGED | FL_FULL_EDICT_CHANGED; // StateChanged() needs engine-only symbols
		}
		RCBOT_DIAG("[RCBOT2] wages-give requester=%d bot=%d amount=%.0f via=%s target=%s requester_wages=%.0f bot_wages=%.0f\n",
			speakerId, engine->GetPlayerUserId(e), wages, givePlugin ? "sm_give" : "direct", target,
			EmpiresPlayerWages(speaker), EmpiresPlayerWages(e));
	}
}

// 5.5a step 1: wages and team pool around a purchase; the difference before/after is the
// price and shows what paid (the game's vehicle_purchase event does not reach our hook).
void LogEmpiresVehicleEcon(const char* phase, int userId, int team, edict_t* player)
{
	float pool = -1.0f;
	EmpiresTeamResources(team, pool);
	const float wages = EmpiresPlayerWages(player);
	EmpiresTeamEconomy::TeamState& state = EmpiresTeamEconomy::Team(team);
	if (std::strcmp(phase, "before") == 0)
	{
		state.pendingUser = userId;
		state.poolBefore = pool;
		state.wagesBefore = wages;
	}
	else if (state.pendingUser == userId)
		EmpiresTeamEconomy::LearnVehicleCost(state, pool, wages);
	RCBOT_DIAG("[RCBOT2] vehicle econ phase=%s userid=%d team=%d wages=%.0f pool=%.0f reserve=%.0f cost=%.0f\n", phase,
		userId, team, wages, pool, EmpiresTeamEconomy::ActiveReserve(state, gpGlobals->curtime), state.vehicleCost);
}

void LogEmpiresFactoryProbe(const char* phase, int userId, edict_t* player, int factoryIndex)
{
	if (!rcbot_empires_debug_log.GetBool() || !EmpiresBinaryOffsetsTrusted() || player == nullptr || engine == nullptr)
		return;
	edict_t* factory = factoryIndex > 0 ? engine->PEntityOfEntIndex(factoryIndex) : nullptr;
	IServerUnknown* pu = player->GetUnknown();
	IServerUnknown* fu = factory != nullptr && !factory->IsFree() ? factory->GetUnknown() : nullptr;
	const char* p = reinterpret_cast<const char*>(pu != nullptr ? pu->GetBaseEntity() : nullptr);
	const char* f = reinterpret_cast<const char*>(fu != nullptr ? fu->GetBaseEntity() : nullptr);
	RCBOT_DIAG("[RCBOT2] vehicle factory-probe phase=%s userid=%d handle=0x%08x factory=%d built=%d can_build_at=%.1f curtime=%.1f\n",
		phase, userId, p != nullptr ? *reinterpret_cast<const unsigned*>(p + 0x1454) : 0u, factoryIndex,
		f != nullptr ? int(*reinterpret_cast<const unsigned char*>(f + 0x492)) : -1,
		f != nullptr ? *reinterpret_cast<const float*>(f + 0x60c) : -1.0f, gpGlobals->curtime);

	// emp_vehicle_build rejects when its ±150 hull at the factory's "build" attachment hits a
	// solid non-player that is not collision group 14 (0x6543c6..0x654ac0, expert 14.11.).
	// The attachment is unknown here: list solid entities within the factory bounds + 150.
	if (std::strcmp(phase, "buy") != 0 || factory == nullptr || factory->GetCollideable() == nullptr)
		return;
	{
		// The game's two checks, rebuilt: blocked hull ±150 at attachment "build" (BE (0,0,200),
		// NF (172.5,0,172.5) local, mask 0x4600400b) and IsInFactory (player hull 1024 down,
		// mask 0x200400b, must hit the factory first).
		const bool nf = CClassInterface::getTeam(factory) == 2;
		matrix3x4_t toWorld;
		AngleMatrix(factory->GetCollideable()->GetCollisionAngles(), factory->GetCollideable()->GetCollisionOrigin(), toWorld);
		Vector build;
		VectorTransform(nf ? Vector(172.5f, 0.0f, 172.5f) : Vector(0.0f, 0.0f, 200.0f), toWorld, build);
		Ray_t blockRay;
		blockRay.Init(build, build, Vector(-150.0f, -150.0f, -150.0f), Vector(150.0f, 150.0f, 150.0f));
		FactoryProbeFilter blockFilter(factory);
		trace_t block;
		enginetrace->TraceRay(blockRay, 0x4600400b, &blockFilter, &block);
		const Vector po = CBotGlobals::entityOrigin(player);
		Ray_t downRay;
		downRay.Init(po, po - Vector(0.0f, 0.0f, 1024.0f), Vector(-16.0f, -16.0f, 0.0f), Vector(16.0f, 16.0f, 72.0f));
		FactoryProbeFilter downFilter(player);
		trace_t down;
		enginetrace->TraceRay(downRay, 0x200400b, &downFilter, &down);
		RCBOT_DIAG("[RCBOT2] vehicle factory-check build=(%.0f %.0f %.0f) blocked_hit=%s blocked_solid=%d blocked_frac=%.2f "
			"me=(%.0f %.0f %.0f) under_hit=%s under_frac=%.3f under_solid=%d\n",
			build.x, build.y, build.z, ProbeHitName(block), block.startsolid ? 1 : 0, block.fraction,
			po.x, po.y, po.z, ProbeHitName(down), down.fraction, down.startsolid ? 1 : 0);
	}
	Vector fmins, fmaxs;
	factory->GetCollideable()->WorldSpaceSurroundingBounds(&fmins, &fmaxs);
	fmins -= Vector(150.0f, 150.0f, 150.0f);
	fmaxs += Vector(150.0f, 150.0f, 150.0f);
	const Vector fo = CBotGlobals::entityOrigin(factory);
	int listed = 0;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && listed < 16; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e == factory || e->GetCollideable() == nullptr)
			continue;
		ICollideable* c = e->GetCollideable();
		if (c->GetSolid() == SOLID_NONE || (c->GetSolidFlags() & (FSOLID_NOT_SOLID | FSOLID_TRIGGER)) != 0)
			continue;
		Vector mins, maxs;
		c->WorldSpaceSurroundingBounds(&mins, &maxs);
		if (maxs.x < fmins.x || mins.x > fmaxs.x || maxs.y < fmins.y || mins.y > fmaxs.y ||
			maxs.z < fmins.z || mins.z > fmaxs.z)
			continue;
		++listed;
		const Vector eo = CBotGlobals::entityOrigin(e);
		RCBOT_DIAG("[RCBOT2] vehicle factory-near factory=%d ent=%d class=%s group=%d dist=%.0f at=(%.0f %.0f %.0f)\n",
			factoryIndex, i, e->GetClassName() != nullptr ? e->GetClassName() : "?", c->GetCollisionGroup(),
			(eo - fo).Length(), eo.x, eo.y, eo.z);
	}
}

const char* StageName(EmpiresVehicleStage stage)
{
	switch (stage)
	{
	case EmpiresVehicleStage::NONE: return "none";
	case EmpiresVehicleStage::GOTO_FACTORY: return "goto-factory";
	case EmpiresVehicleStage::BUYING: return "buying";
	case EmpiresVehicleStage::WAIT_SPAWN: return "wait-spawn";
	case EmpiresVehicleStage::APPROACH: return "approach";
	case EmpiresVehicleStage::ENTERING: return "entering";
	case EmpiresVehicleStage::DRIVING: return "driving";
	case EmpiresVehicleStage::STUN_EXIT: return "stun-exit";
	case EmpiresVehicleStage::GIVE_UP_EXIT: return "give-up-exit";
	case EmpiresVehicleStage::REPAIR_ASSIST: return "repair-assist";
	case EmpiresVehicleStage::STUN_THROW: return "stun-throw";
	}
	return "?";
}

float NormalizeYaw(float yaw)
{
	while (yaw > 180.0f) yaw -= 360.0f;
	while (yaw < -180.0f) yaw += 360.0f;
	return yaw;
}

float YawTo(const Vector& from, const Vector& to)
{
	return std::atan2(to.y - from.y, to.x - from.x) * 180.0f / kPi;
}

Vector YawDir(float yaw)
{
	const float r = yaw * kPi / 180.0f;
	return Vector(std::cos(r), std::sin(r), 0.0f);
}

// World ground under p within kRoadProbeDown of refZ. World only: the road is
// world geometry, everything below it is void (rainbowroad) or a cliff drop.
// Ford depth of the vehicle being steered (set in tickEmpiresVehicle), 0 = no water check.
float g_driveWaterDepth = 0.0f;

bool SampleVehicleTerrainZ(const Vector& p, float refZ, float maxRise, bool steepIsDrop, float& outGroundZ)
{
	outGroundZ = refZ;
	if (enginetrace == nullptr)
		return true;
	Ray_t ray;
	ray.Init(Vector(p.x, p.y, refZ + kRoadProbeUp), Vector(p.x, p.y, refZ - kRoadProbeDown));
	CTraceFilterWorldOnly filter;
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &filter, &hit);
	if ((hit.fraction >= 1.0f || hit.allsolid || hit.startsolid) && maxRise > kRoadProbeUp)
	{
		// The probe started inside rising ground (DMZ run 20261127-215241: a tank below a ~20 deg hill
		// read the uphill heading as a drop and rocked between +-50 deg for minutes). Look again from
		// above; a drivable surface there is ground, a steep face is not.
		Ray_t high;
		high.Init(Vector(p.x, p.y, refZ + maxRise), Vector(p.x, p.y, refZ + kRoadProbeUp - 1.0f));
		trace_t top;
		enginetrace->TraceRay(high, MASK_PLAYERSOLID_BRUSHONLY, &filter, &top);
		if (top.startsolid || top.fraction >= 1.0f || top.plane.normal.z < 0.7f)
			return false;
		if (g_driveWaterDepth > 0.0f &&
			(enginetrace->GetPointContents(top.endpos + Vector(0, 0, g_driveWaterDepth)) & MASK_WATER) != 0)
			return false;
		outGroundZ = top.endpos.z;
		return true;
	}
	if (hit.fraction >= 1.0f || hit.allsolid)
		return false;
	// A steep face falling away below the vehicle is no ground it can stop or turn on (it slides down
	// to the cliff below). A steep face above it is uphill: rising steep ground behind a fresh factory
	// exit ended its back-turns (reason=rear) and the vehicle rolled down the other side (20261205-180930).
	if (steepIsDrop && rcbot_empires_vehicle_steep_ground.GetBool() && !hit.startsolid && hit.plane.normal.z < 0.8f &&
		hit.endpos.z < refZ - 16.0f)
		return false;
	// Sea floor is ground for the trace, but a body centre under water drowns the vehicle
	// (20 HP/s, engine off). g_driveWaterDepth is the driven vehicle's ford depth.
	if (g_driveWaterDepth > 0.0f &&
		(enginetrace->GetPointContents(hit.endpos + Vector(0, 0, g_driveWaterDepth)) & MASK_WATER) != 0)
		return false;
	outGroundZ = hit.startsolid ? refZ : hit.endpos.z;
	return true;
}

bool GroundAt(const Vector& p, float refZ, float maxRise, bool steepIsDrop)
{
	float groundZ = refZ;
	return SampleVehicleTerrainZ(p, refZ, maxRise, steepIsDrop, groundZ);
}

// trigger_push volumes (rainbowroad boost pads push with 700000). Against the
// push they are an invisible wall: both test vehicles stuck at the box edge.
struct PushZone
{
	edict_t* edict;
	Vector mins;
	Vector maxs;
	Vector dir; // horizontal world push direction
};
std::vector<PushZone> g_pushZones;
float g_pushZonesAt = -1.0f;

void RefreshPushZones()
{
	const float now = gpGlobals->curtime;
	if (g_pushZonesAt >= 0.0f && now >= g_pushZonesAt && now - g_pushZonesAt < 5.0f)
		return;
	g_pushZonesAt = now;
	g_pushZones.clear();
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (!IsClass(e, "trigger_push") || e->GetCollideable() == nullptr)
			continue;
		IServerUnknown* unknown = e->GetUnknown();
		CBaseEntity* entity = unknown != nullptr ? unknown->GetBaseEntity() : nullptr;
		const datamap_t* map = entity != nullptr ? CBaseEntity_GetDataDescMap(entity) : nullptr;
		const unsigned dirOffset = map != nullptr ? UTIL_FindInDataMap(map, "m_vecPushDir") : 0;
		const unsigned offOffset = map != nullptr ? UTIL_FindInDataMap(map, "m_bDisabled") : 0;
		if (dirOffset == 0)
			continue;
		if (offOffset != 0 && *reinterpret_cast<const bool*>(reinterpret_cast<const char*>(entity) + offOffset))
			continue;
		// Activate() stores the direction in entity space.
		const Vector local = *reinterpret_cast<const Vector*>(reinterpret_cast<const char*>(entity) + dirOffset);
		matrix3x4_t toWorld;
		AngleMatrix(e->GetCollideable()->GetCollisionAngles(), toWorld);
		Vector world;
		VectorRotate(local, toWorld, world);
		world.z = 0.0f;
		if (world.NormalizeInPlace() < 0.2f)
			continue; // mostly vertical
		PushZone zone;
		zone.edict = e;
		e->GetCollideable()->WorldSpaceSurroundingBounds(&zone.mins, &zone.maxs);
		zone.dir = world;
		g_pushZones.push_back(zone);
	}
	static size_t s_logged = size_t(-1);
	if (s_logged != g_pushZones.size())
	{
		s_logged = g_pushZones.size();
		for (const PushZone& zone : g_pushZones)
			RCBOT_DIAG("[RCBOT2] vehicle push-zone idx=%d min=(%.0f %.0f %.0f) max=(%.0f %.0f %.0f) dir=(%.2f %.2f)\n",
				engine->IndexOfEdict(zone.edict), zone.mins.x, zone.mins.y, zone.mins.z,
				zone.maxs.x, zone.maxs.y, zone.maxs.z, zone.dir.x, zone.dir.y);
	}
}

// True when p lies in a horizontal push volume.
bool PushAgainst(const Vector& p, float yaw)
{
	(void)yaw; // either direction is avoided, see below
	for (const PushZone& zone : g_pushZones)
	{
		if (p.x < zone.mins.x || p.x > zone.maxs.x || p.y < zone.mins.y || p.y > zone.maxs.y ||
			p.z < zone.mins.z - 150.0f || p.z > zone.maxs.z)
			continue;
		// Against the push it is a wall; with it the boost (rainbowroad 700000)
		// spins the vehicle at ~1700 u/s (run 201308). Avoid both.
		return true;
	}
	return false;
}

// Ground along a heading: centre line at half and full look-ahead plus both
// sides of the vehicle at full look-ahead; no opposing push volume ahead.
bool SafeHeading(const Vector& origin, float yaw, float lookAhead)
{
	const Vector dir = YawDir(yaw);
	const Vector side(-dir.y, dir.x, 0.0f);
	const float refZ = origin.z;
	const float pushLook = (std::max)(lookAhead, 350.0f);
	if (PushAgainst(origin + dir * pushLook, yaw) ||
		PushAgainst(origin + dir * pushLook + side * 100.0f, yaw) ||
		PushAgainst(origin + dir * pushLook - side * 100.0f, yaw))
		return false;
	const float rise = rcbot_empires_vehicle_slope_ground.GetBool() ? 0.7f : 0.0f;
	return GroundAt(origin + dir * (lookAhead * 0.5f), refZ, rise * lookAhead * 0.5f, true) &&
		GroundAt(origin + dir * lookAhead, refZ, rise * lookAhead, true) &&
		GroundAt(origin + dir * lookAhead + side * 80.0f, refZ, rise * lookAhead, true) &&
		GroundAt(origin + dir * lookAhead - side * 80.0f, refZ, rise * lookAhead, true);
}

// Distance from p to the nearest drop in direction yaw (searched up to range).
float DropDistance(const Vector& p, float yaw, float range)
{
	const Vector dir = YawDir(yaw);
	for (float d = 150.0f; d <= range; d += 150.0f)
		if (!GroundAt(p + dir * d, p.z))
			return d;
	return range * 2.0f;
}

// World-only sight line a vehicle body can follow (two traces at its half width).
// Sight for vehicle targets: world and buildings block (a world-only trace let tanks in the
// enemy base shoot at infantry inside and behind barracks, human test 15.11.). Movement
// checks with a driven vehicle also see wrecks; live tanks and players can move out of the way.

// First engineer wall (finished or not) across the next `reach` units of the route, 0 = none. The route is
// planned every 4 s only: at 550 u/s a tank ran onto a wall placed 900 ahead before it knew of it and
// beached on the 58 high piece (runs 20261204, dev_vehicle_obstacle.sh ... emp_eng_walls).
int EngineerWallOnRoute(const Vector& origin, const std::vector<Vector>& route, std::size_t index, float half,
	float reach, float& ahead)
{
	if (enginetrace == nullptr)
		return 0;
	int found = 0;
	ahead = reach;
	const Vector mins(-half, -half, 20.0f), maxs(half, half, 70.0f);
	for (const EmpiresSnapshotWall& wall : GetEmpiresWorldSnapshot().walls)
	{
		if (wall.isMapWall || !wall.solid || wall.handle == nullptr || wall.edict == nullptr ||
			Dist2D(origin, wall.origin) > reach + 400.0f || !RCBotNavMesh::IsSolidTallEngineerWall(wall.edict, true))
			continue;
		Vector from = origin;
		float walked = 0.0f;
		for (std::size_t k = index; k < route.size() && walked < ahead; ++k)
		{
			const float length = Dist2D(from, route[k]);
			Ray_t ray;
			ray.Init(from, route[k], mins, maxs);
			trace_t hit;
			enginetrace->ClipRayToEntity(ray, MASK_PLAYERSOLID, wall.handle, &hit);
			if (hit.startsolid && k == index)
				break; // already against it: the stuck handling backs off
			if (hit.startsolid || hit.fraction < 1.0f)
			{
				const float at = walked + length * (hit.startsolid ? 0.0f : hit.fraction);
				if (at < ahead)
				{
					ahead = at;
					found = wall.entIndex;
				}
				break;
			}
			walked += length;
			from = route[k];
		}
	}
	return found;
}


// 9.8: the context-steering traces run level, so a rising drivable slope (normal z >= 0.7) beside or ahead of
// the route read as a wall: on Palmbay the CV was steered away from the uphill route, down the shore bank at
// 585 u/s (runs 20261127-190553/-190533), and the side traces reported a passage on open ground.
float CtxWallFraction(const trace_t& hit)
{
	if (rcbot_empires_vehicle_ctx_ground_slopes.GetBool() && !hit.startsolid && hit.fraction < 1.0f &&
		hit.plane.normal.z >= 0.7f)
		return 1.0f;
	return hit.fraction;
}

// Consistent chassis-relative trace height (~42 HU above the bottom of the vehicle OBB).
// APC/Light/AFV origins sit ~40 HU above the ground (OBBMins.z ~ -36), so a fixed +48 trace ran
// ~88 HU above ground and shot straight over low solid prop_dynamic obstacles (crossroads 20261127-162205
// BE APC veh=563 hung on prop_dynamic #221 at z=-240).
float VehicleTraceLift(const edict_t* vehicle)
{
	edict_t* edict = const_cast<edict_t*>(vehicle);
	if (edict != nullptr && !edict->IsFree() && edict->GetCollideable() != nullptr)
		return (std::max)(8.0f, (std::min)(48.0f, edict->GetCollideable()->OBBMins().z + 42.0f));
	return 42.0f;
}

float VehicleRoofTraceLift(const edict_t* vehicle, int chassis)
{
	return EmpiresVehicleClearance::RoofTraceLiftFromOrigin(chassis, VehicleTraceLift(vehicle));
}

bool DriveLineClear(const Vector& from, const Vector& to, float halfWidth, const edict_t* drivenCV,
	trace_t* blockedBy, bool buildingsOnly, int chassis)
{
	Vector dir = to - from;
	dir.z = 0.0f;
	const float len = dir.Length();
	if (len < 1.0f)
		return true;
	dir /= len;
	const Vector side(-dir.y, dir.x, 0.0f);
	const float fromLift = VehicleTraceLift(drivenCV);
	constexpr float kGoalLift = 42.0f; // route points sit on the navmesh floor
	// TODO 45: Always use CVehicleSightFilter (even when drivenCV == nullptr) so DriveLineClear
	// detects solid static props, prop_dynamic gate pillars, func_button/func_brush, and buildings
	// instead of falling back to CTraceFilterWorldOnly (which ignored all props).
	CVehicleSightFilter filter(drivenCV, buildingsOnly);
	for (const float s : {-1.0f, 1.0f})
	{
		const Vector a = from + side * (s * halfWidth) + Vector(0, 0, fromLift);
		const Vector b = to + side * (s * halfWidth) + Vector(0, 0, kGoalLift);
		trace_t hit;
		Ray_t ray;
		ray.Init(a, b);
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
		if (hit.fraction < 1.0f)
		{
			if (blockedBy != nullptr)
				*blockedBy = hit;
			return false;
		}
	}
	if (chassis >= 0 && !buildingsOnly)
	{
		const float fromRoof = VehicleRoofTraceLift(drivenCV, chassis);
		const float goalRoof = (std::max)(kGoalLift + 24.0f,
			EmpiresVehicleClearance::RequiredClearanceForChassis(chassis) - EmpiresVehicleClearance::kRoofRayInsetBelowTop);
		trace_t hit;
		Ray_t ray;
		ray.Init(from + Vector(0, 0, fromRoof), to + Vector(0, 0, goalRoof));
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
		if (hit.startsolid || CtxWallFraction(hit) < 1.0f)
		{
			if (blockedBy != nullptr)
				*blockedBy = hit;
			return false;
		}
	}
	return true;
}

void MeasureVehicleSideClearance(const edict_t* vehicle, const Vector& origin, float headingDeg,
	float maxProbe, float& outLeftClear, float& outRightClear)
{
	outLeftClear = maxProbe;
	outRightClear = maxProbe;
	if (enginetrace == nullptr || maxProbe <= 1.0f)
		return;
	const float lift = VehicleTraceLift(vehicle);
	const Vector start = origin + Vector(0, 0, lift);
	const Vector fwd = YawDir(headingDeg);
	const Vector left(-fwd.y, fwd.x, 0.0f);
	CVehicleSightFilter solids(vehicle);
	auto probeDir = [&](const Vector& dir) {
		Ray_t ray;
		ray.Init(start, start + dir * maxProbe);
		trace_t hit;
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &solids, &hit);
		if (hit.startsolid)
			return 0.0f;
		return hit.fraction * maxProbe;
	};
	outLeftClear = probeDir(left);
	outRightClear = probeDir(-left);
}

void MeasureVehicleLongitudinalClearance(const edict_t* vehicle, const Vector& origin, float headingDeg,
	float vehicleWidth, float maxProbe, float& outFrontClear, float& outRearClear, int chassis)
{
	outFrontClear = maxProbe;
	outRearClear = maxProbe;
	if (enginetrace == nullptr || maxProbe <= 1.0f)
		return;
	const float lift = VehicleTraceLift(vehicle);
	const float roofLift = chassis >= 0 ? VehicleRoofTraceLift(vehicle, chassis) : -1.0f;
	float halfLen = 125.0f;
	edict_t* vehEdict = const_cast<edict_t*>(vehicle);
	if (vehEdict != nullptr && !vehEdict->IsFree() && vehEdict->GetCollideable() != nullptr)
	{
		const Vector size = vehEdict->GetCollideable()->OBBMaxs() - vehEdict->GetCollideable()->OBBMins();
		if (size.y > 80.0f && size.y < 500.0f)
			halfLen = (std::max)(90.0f, (std::min)(175.0f, size.y * 0.5f));
	}
	const float halfWidth = (std::max)(40.0f, vehicleWidth * 0.5f);
	const float lateralProbe = (std::max)(24.0f, halfWidth * 0.65f);
	const Vector center = origin + Vector(0, 0, lift);
	const Vector fwd = YawDir(headingDeg);
	const Vector left(-fwd.y, fwd.x, 0.0f);

	class CKTurnLongitudinalFilter : public CVehicleSightFilter
	{
	public:
		explicit CKTurnLongitudinalFilter(const edict_t* self)
			: CVehicleSightFilter(self, false, false), m_self(self) {}
		bool ShouldHitEntity(IHandleEntity* handle, int contentsMask) override
		{
			if (CVehicleSightFilter::ShouldHitEntity(handle, contentsMask))
				return true;
			if (handle == nullptr)
				return false;
			IServerUnknown* unknown = static_cast<IServerUnknown*>(handle);
			IServerNetworkable* net = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
			edict_t* e = net != nullptr ? net->GetEdict() : nullptr;
			return e != nullptr && e != m_self && e->GetClassName() != nullptr &&
				std::strcmp(e->GetClassName(), "emp_vehicle") == 0;
		}
	private:
		const edict_t* m_self;
	} filter(vehicle);

	// Inset side trace starts safely if a flank is right next to a parallel street wall so
	// flank startsolid never falsely reports 0 longitudinal room.
	Vector starts[3] = { center, center, center };
	const float latSigns[2] = { -1.0f, 1.0f };
	for (int i = 0; i < 2; ++i)
	{
		const Vector sideTarget = center + left * (latSigns[i] * lateralProbe);
		Ray_t sRay;
		sRay.Init(center, sideTarget);
		trace_t sHit;
		enginetrace->TraceRay(sRay, MASK_PLAYERSOLID, &filter, &sHit);
		const float safeFrac = sHit.startsolid ? 0.0f : (sHit.fraction < 1.0f ? sHit.fraction * 0.5f : 1.0f);
		starts[i + 1] = center + left * (latSigns[i] * lateralProbe * safeFrac);
	}

	const float totalRay = halfLen + maxProbe;
	auto probeAxis = [&](const Vector& dir) -> float {
		float minFree = maxProbe;
		for (int i = 0; i < 3; ++i)
		{
			Ray_t ray;
			ray.Init(starts[i], starts[i] + dir * totalRay);
			trace_t hit;
			enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
			const float frac = hit.startsolid ? 0.0f : CtxWallFraction(hit);
			const float distBeyondBumper = (std::max)(0.0f, frac * totalRay - halfLen);
			if (distBeyondBumper < minFree)
				minFree = distBeyondBumper;
		}
		if (roofLift > lift)
		{
			const Vector roofStart = origin + Vector(0, 0, roofLift);
			Ray_t roofRay;
			roofRay.Init(roofStart, roofStart + dir * totalRay);
			trace_t roofHit;
			enginetrace->TraceRay(roofRay, MASK_PLAYERSOLID, &filter, &roofHit);
			const float roofFrac = roofHit.startsolid ? 0.0f : CtxWallFraction(roofHit);
			const float roofFree = (std::max)(0.0f, roofFrac * totalRay - halfLen);
			if (roofFree < minFree)
				minFree = roofFree;
		}
		// Cap against active func_vehicleclip brushes along the tested direction (center-line
		// width so parallel sidewalk clips beside a street do not falsely report 0 longitudinal room).
		const float clipProbeW = (std::max)(64.0f, vehicleWidth * 0.55f);
		if (minFree > 40.0f && RCBotNavMesh::VehicleClipBlocks(origin, origin + dir * (halfLen + minFree), clipProbeW))
		{
			if (RCBotNavMesh::VehicleClipBlocks(origin, origin + dir * (halfLen + 45.0f), clipProbeW))
				minFree = 0.0f;
			else if (minFree > 140.0f && RCBotNavMesh::VehicleClipBlocks(origin, origin + dir * (halfLen + 140.0f), clipProbeW))
				minFree = 90.0f;
			else
				minFree = (std::min)(minFree, 180.0f);
		}
		return minFree;
	};
	outFrontClear = probeAxis(fwd);
	outRearClear = probeAxis(-fwd);
}

// TODO 48 (Stage 2): Probe curved turning-circle arc clearance (forward or reverse, left/straight/right)
// along exact midpoint circular-arc chords using chassis minRadius. Checks world/props/buildings/vehicles,
// outer-corner sweep, steep cliff drops, low roof clearance, and func_vehicleclip brushes.
float MeasureVehicleCurvedArcClearance(const edict_t* vehicle, const Vector& origin, float headingDeg,
	float vehicleWidth, int chassis, float forwardDir, float turnRateSign, float maxArcDist,
	Vector* outEndPos, float* outEndHeading)
{
	if (outEndPos != nullptr)
		*outEndPos = origin;
	if (outEndHeading != nullptr)
		*outEndHeading = headingDeg;
	if (enginetrace == nullptr || maxArcDist <= 1.0f)
		return maxArcDist;

	constexpr int kArcSteps = 4;
	const float stepDist = maxArcDist / static_cast<float>(kArcSteps);
	const float turnRadius = EmpiresContextSteer::ProfileForChassis(chassis >= 0 ? chassis : 3).minRadius;
	EmpiresContextSteer::CurvedArcPoint pts[kArcSteps];
	const int nPts = EmpiresContextSteer::SampleCurvedArc(
		origin.x, origin.y, headingDeg, forwardDir, turnRateSign, turnRadius, stepDist, kArcSteps, pts, kArcSteps);
	if (nPts <= 0)
		return 0.0f;

	const float lift = VehicleTraceLift(vehicle);
	const float roofLift = chassis >= 0 ? VehicleRoofTraceLift(vehicle, chassis) : -1.0f;
	float halfLen = 125.0f;
	edict_t* vehEdict = const_cast<edict_t*>(vehicle);
	if (vehEdict != nullptr && !vehEdict->IsFree() && vehEdict->GetCollideable() != nullptr)
	{
		const Vector size = vehEdict->GetCollideable()->OBBMaxs() - vehEdict->GetCollideable()->OBBMins();
		if (size.y > 80.0f && size.y < 500.0f)
			halfLen = (std::max)(90.0f, (std::min)(175.0f, size.y * 0.5f));
	}
	const float halfWidth = (std::max)(40.0f, vehicleWidth * 0.5f);
	const float sideProbe = (std::max)(24.0f, halfWidth * 0.60f);
	const float clipProbeW = (std::max)(64.0f, vehicleWidth * 0.50f);
	const float dirSign = (forwardDir >= 0.0f) ? 1.0f : -1.0f;

	class CCurvedArcFilter : public CVehicleSightFilter
	{
	public:
		explicit CCurvedArcFilter(const edict_t* self)
			: CVehicleSightFilter(self, false, false), m_self(self) {}
		bool ShouldHitEntity(IHandleEntity* handle, int contentsMask) override
		{
			if (CVehicleSightFilter::ShouldHitEntity(handle, contentsMask))
				return true;
			if (handle == nullptr)
				return false;
			IServerUnknown* unknown = static_cast<IServerUnknown*>(handle);
			IServerNetworkable* net = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
			edict_t* e = net != nullptr ? net->GetEdict() : nullptr;
			return e != nullptr && e != m_self && e->GetClassName() != nullptr &&
				std::strcmp(e->GetClassName(), "emp_vehicle") == 0;
		}
	private:
		const edict_t* m_self;
	} filter(vehicle);

	// Sweeping outer corner side: when driving forward turning left (+1), outer bumper is right (-1);
	// when reversing turning nose left (+1), tail swings right (-1) so outer rear corner is right (-1).
	const float outerLatSign = (turnRateSign > 0.1f) ? -1.0f : ((turnRateSign < -0.1f) ? 1.0f : 0.0f);

	// TODO 55: Project each curved arc step onto real terrain ground Z so uphill slopes never
	// bury `prevPos` underground (which triggered hitC.startsolid -> bestFrac=0 phantom walls).
	float startGroundZ = origin.z + lift - 42.0f;
	(void)SampleVehicleTerrainZ(origin, origin.z, kRoadProbeUp, false, startGroundZ);
	const float originAboveGround = origin.z - startGroundZ;
	const float hullAboveGround = 42.0f;
	const float roofAboveGround = (roofLift > lift) ? ((roofLift - lift) + hullAboveGround) : -1.0f;
	float curGroundZ = startGroundZ;

	Vector prevPos = origin;
	float prevHeading = headingDeg;
	float clearDist = 0.0f;
	for (int i = 0; i < nPts; ++i)
	{
		const Vector curFwd = YawDir(pts[i].headingDeg);
		const Vector prevFwd = YawDir(prevHeading);
		const Vector prevLeft(-prevFwd.y, prevFwd.x, 0.0f);
		const Vector curLeft(-curFwd.y, curFwd.x, 0.0f);

		const float stepMaxRise = (std::max)(kRoadProbeUp, stepDist * 0.75f + 40.0f);
		float nextGroundZ = curGroundZ;
		const Vector nextProbe(pts[i].x, pts[i].y, curGroundZ + originAboveGround);
		if (!SampleVehicleTerrainZ(nextProbe, prevPos.z, stepMaxRise, true, nextGroundZ))
			break;
		const Vector nextPos(pts[i].x, pts[i].y, nextGroundZ + originAboveGround);

		// Leading bumper point at the end of this chord (checks cliff drops & solid hits at real bumper extent).
		const Vector bumperEnd = nextPos + curFwd * (dirSign * halfLen * 0.70f);
		float bumperGroundZ = nextGroundZ;
		if (!SampleVehicleTerrainZ(bumperEnd, nextPos.z, (std::max)(kRoadProbeUp, halfLen * 0.75f + 40.0f), true, bumperGroundZ))
			break;

		// Centerline + outer sweeping corner trace along this terrain-projected arc chord.
		const float segStartZ = curGroundZ + hullAboveGround;
		const float segEndZ = bumperGroundZ + hullAboveGround;
		const Vector segStartC(prevPos.x, prevPos.y, segStartZ);
		const Vector segEndC(nextPos.x + curFwd.x * (dirSign * halfLen * 0.55f),
			nextPos.y + curFwd.y * (dirSign * halfLen * 0.55f), segEndZ);
		Ray_t rayC;
		rayC.Init(segStartC, segEndC);
		trace_t hitC;
		enginetrace->TraceRay(rayC, MASK_PLAYERSOLID, &filter, &hitC);
		float bestFrac = hitC.startsolid ? 0.0f : CtxWallFraction(hitC);

		if (bestFrac > 0.0f && outerLatSign != 0.0f)
		{
			const Vector cornerStart(prevPos.x + prevLeft.x * (outerLatSign * sideProbe),
				prevPos.y + prevLeft.y * (outerLatSign * sideProbe), segStartZ);
			const Vector cornerEnd(nextPos.x + curFwd.x * (dirSign * halfLen * 0.65f) + curLeft.x * (outerLatSign * sideProbe),
				nextPos.y + curFwd.y * (dirSign * halfLen * 0.65f) + curLeft.y * (outerLatSign * sideProbe), segEndZ);
			Ray_t rayS;
			rayS.Init(cornerStart, cornerEnd);
			trace_t hitS;
			enginetrace->TraceRay(rayS, MASK_PLAYERSOLID, &filter, &hitS);
			// Only trust corner trace if its start is not already inside a parallel wall.
			if (!hitS.startsolid)
				bestFrac = (std::min)(bestFrac, CtxWallFraction(hitS));
		}

		if (bestFrac > 0.0f && roofAboveGround > hullAboveGround)
		{
			Ray_t rayR;
			rayR.Init(Vector(prevPos.x, prevPos.y, curGroundZ + roofAboveGround),
				Vector(nextPos.x + curFwd.x * (dirSign * halfLen * 0.55f),
					nextPos.y + curFwd.y * (dirSign * halfLen * 0.55f), bumperGroundZ + roofAboveGround));
			trace_t hitR;
			enginetrace->TraceRay(rayR, MASK_PLAYERSOLID, &filter, &hitR);
			const float roofFrac = hitR.startsolid ? 0.0f : CtxWallFraction(hitR);
			bestFrac = (std::min)(bestFrac, roofFrac);
		}

		if (bestFrac < 0.99f)
		{
			const float segLen = (segEndC - segStartC).Length2D();
			const float partial = (std::max)(0.0f, bestFrac * segLen - halfLen * 0.55f);
			clearDist += (std::min)(stepDist, partial);
			break;
		}
		if (RCBotNavMesh::VehicleClipBlocks(prevPos, nextPos, clipProbeW))
			break;

		clearDist = pts[i].arcDist;
		curGroundZ = nextGroundZ;
		prevPos = nextPos;
		prevHeading = pts[i].headingDeg;
		if (outEndPos != nullptr)
			*outEndPos = prevPos;
		if (outEndHeading != nullptr)
			*outEndHeading = prevHeading;
	}
	return clearDist;
}

// Full-lock turn response from the turn-test samples (20261119-103539/-103623, 1x,
// full side input for 0.5 s): yaw starts after ~0.25 s and peaks at ~85 deg/s at
// ~680 HU/s (NF Light) and ~67 deg/s at ~725 HU/s (BE AFV), i.e. about 1000 and
// 850 HU/s^2 lateral. Per-chassis profiles live in EmpiresContextSteer.

VehicleTurnModel TurnModel(int chassis)
{
	const EmpiresContextSteer::TurnProfile p = EmpiresContextSteer::ProfileForChassis(chassis);
	return {p.lateralAccel, p.minRadius};
}

// Radius of a full-lock arc at this speed; side input s gives radius / |s|.
float TurnRadius(int chassis, float speed)
{
	return EmpiresContextSteer::TurnRadiusFor(chassis, speed);
}

float RouteCurveSpeed(const Vector& origin, const std::vector<Vector>& route, std::size_t first, int chassis,
	bool chassisBrakeDecel, float overrideBrakeDecel, float latAccelScale)
{
	if (first >= route.size())
		return 0.0f;
	constexpr std::size_t kMaxPoints = 32;
	EmpiresContextSteer::Point2D pts[kMaxPoints];
	std::size_t count = 0;
	float dist = 0.0f;
	Vector prev = origin;
	for (std::size_t i = first; i < route.size() && count < kMaxPoints; ++i)
	{
		pts[count++] = {route[i].x, route[i].y};
		dist += Dist2D(prev, route[i]);
		prev = route[i];
		if (dist > 1900.0f)
			break;
	}
	EmpiresContextSteer::TurnProfile profile = EmpiresContextSteer::ProfileForChassis(chassis);
	if (latAccelScale > 0.1f && std::fabs(latAccelScale - 1.0f) > 1.0e-3f)
		profile.lateralAccel *= (std::max)(0.68f, (std::min)(1.25f, latAccelScale));
	const float decel = overrideBrakeDecel > 50.0f
		? overrideBrakeDecel
		: (chassisBrakeDecel ? profile.brakeDecel : EmpiresContextSteer::kBrakeDecel);
	return EmpiresContextSteer::PolylineCurveSpeed({origin.x, origin.y}, pts, count, 0, profile, decel);
}

// A damaged vehicle's call for engineers (emp_menu_command 30), one per team.
RepairRequest s_repairRequest[4];
// TODO 8.4: the engineer walking with a tank (one per team).
EscortClaim s_escortClaim[4];
EmpiresAmmoRequest s_ammoRequest[4][kEmpiresAmmoRequestSlots];

} // namespace EmpiresVehicleInternal

// TODO 32 (user 29.11.): the team director checks for core damage on the own CV (an armor side used up).
int EmpiresVehicleArmorSide(const edict_t* e, int side)
{
	return ReadArmorSide(e, side);
}

// Hull plus all armor sides; used to see whether a rocket hit (bot_empires_skirmish.cpp).
bool EmpiresVehicleDamageTotal(const edict_t* e, float& out)
{
	if (!ReadVehicleHealth(e, out))
		return false;
	for (int k = 0; k < 4; ++k)
		out += static_cast<float>((std::max)(0, ReadArmorSide(e, k)));
	return true;
}

EmpiresAmmoRequest* EmpiresAmmoRequests(int team)
{
	return s_ammoRequest[team >= 0 && team <= 3 ? team : 0];
}

void EmpiresRecordHumanRepairCall(edict_t* player)
{
	if (!rcbot_empires_tactical_callouts.GetBool() || player == nullptr || player->IsFree() ||
		engine == nullptr || gpGlobals == nullptr || playerinfomanager == nullptr)
		return;
	if (!EmpiresIsHuman(player))
		return;
	IPlayerInfo* info = playerinfomanager->GetPlayerInfo(player);
	if (info == nullptr || !info->IsConnected() || info->IsDead())
		return;
	const int team = info->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	CBotEmpires* reader = nullptr;
	for (int slot = 0; slot < RCBOT_MAXPLAYERS && reader == nullptr; ++slot)
	{
		CBot* b = CBots::getBot(slot);
		if (b != nullptr && b->inUse() && b->getEdict() != nullptr)
			reader = static_cast<CBotEmpires*>(b);
	}
	if (reader == nullptr)
		return;
	const int vehIdx = EmpiresVehiclePlayerVehicle(reader, player);
	edict_t* veh = vehIdx > 0 && vehIdx < gpGlobals->maxEntities ? engine->PEntityOfEntIndex(vehIdx) : nullptr;
	if (veh == nullptr || veh->IsFree() || !IsClass(veh, "emp_vehicle") || CClassInterface::getTeam(veh) != team)
		return;
	RepairRequest& r = s_repairRequest[team];
	const float now = gpGlobals->curtime;
	const int uid = engine->GetPlayerUserId(player);
	r.vehicle = vehIdx;
	r.driverUserId = uid;
	r.origin = CBotGlobals::entityOrigin(veh);
	r.until = now + 45.0f;
	if (r.engineerUserId < 0 || now > r.claimUntil)
	{
		r.engineerUserId = -1;
		r.claimUntil = 0.0f;
	}
	r.baseScan = true;
	r.human = true;
	r.armorDamaged = true;
	r.side = -1;
	RCBOT_DIAG("[RCBOT2] buddy-repair call-recorded team=%d human=%d veh=%d\n", team, uid, vehIdx);
}

EmpiresAmmoRequest* EmpiresAmmoRequestForVehicle(int team, int vehicle, bool create)
{
	if (vehicle <= 0 || gpGlobals == nullptr)
		return nullptr;
	const float now = gpGlobals->curtime;
	EmpiresAmmoRequest* slots = EmpiresAmmoRequests(team);
	auto live = [now](const EmpiresAmmoRequest& r) { return r.vehicle > 0 && now <= r.until; };
	auto held = [now](const EmpiresAmmoRequest& r) { return r.engineerUserId >= 0 && now <= r.claimUntil; };
	// Eviction priority: dead (0) -> unheld proactive (1) -> held proactive (2) -> unheld explicit (3) -> held explicit (4).
	auto rank = [&](const EmpiresAmmoRequest& r) {
		if (!live(r))
			return 0;
		if (r.proactive)
			return held(r) ? 2 : 1;
		return held(r) ? 4 : 3;
	};
	EmpiresAmmoRequest* spare = nullptr;
	for (int i = 0; i < kEmpiresAmmoRequestSlots; ++i)
	{
		EmpiresAmmoRequest& r = slots[i];
		if (live(r) && r.vehicle == vehicle)
			return &r;
		// Prefer a dead slot, then a live one no engineer holds, each the one that runs out first.
		if (spare == nullptr || rank(r) < rank(*spare) || (rank(r) == rank(*spare) && r.until < spare->until))
			spare = &r;
	}
	if (!create || spare == nullptr)
		return nullptr;
	*spare = EmpiresAmmoRequest();
	spare->vehicle = vehicle;
	return spare;
}

void EmpiresAmmoRequestClear(int team, int vehicle)
{
	EmpiresAmmoRequest* slots = EmpiresAmmoRequests(team);
	for (int i = 0; i < kEmpiresAmmoRequestSlots; ++i)
		if (vehicle > 0 && slots[i].vehicle == vehicle)
			slots[i] = EmpiresAmmoRequest();
}

namespace EmpiresVehicleInternal
{
bool IsRepairableVehicleClass(const edict_t* e)
{
	return IsClass(e, "emp_vehicle") || IsClass(e, "emp_nf_commander") || IsClass(e, "emp_imp_commander");
}

edict_t* RepairRequestVehicle(int team)
{
	if (team < 0 || team > 3 || gpGlobals == nullptr)
		return nullptr;
	RepairRequest& r = s_repairRequest[team];
	if (r.vehicle <= 0 || gpGlobals->curtime > r.until)
		return nullptr;
	edict_t* e = engine->PEntityOfEntIndex(r.vehicle);
	if (e == nullptr || e->IsFree() || !IsRepairableVehicleClass(e))
		return nullptr;
	return e;
}

// Point of the vehicle's oriented box nearest to p.
Vector NearestOnVehicle(edict_t* vehicle, const Vector& p)
{
	ICollideable* c = vehicle->GetCollideable();
	if (c == nullptr)
		return CBotGlobals::entityOrigin(vehicle);
	matrix3x4_t toWorld;
	AngleMatrix(c->GetCollisionAngles(), c->GetCollisionOrigin(), toWorld);
	Vector local;
	VectorITransform(p, toWorld, local);
	const Vector mins = c->OBBMins(), maxs = c->OBBMaxs();
	for (int i = 0; i < 3; ++i)
		local[i] = (std::max)(mins[i], (std::min)(maxs[i], local[i]));
	Vector out;
	VectorTransform(local, toWorld, out);
	return out;
}

} // namespace EmpiresVehicleInternal

int EmpiresVehicleReadInt(const CBotEmpires* bot, const edict_t* e, const char* prop, int fallback)
{
	if (bot == nullptr)
		return fallback;
	int value = fallback;
	if (!bot->readEmpiresEntityIntProperty(e, prop, value))
		return fallback;
	return value;
}

// Which fire button reaches which loaded weapon in the turret's active group. Weapon IDs are
// the order in scripts/vehicle_weapons.txt: 0-11 machine guns (type 0; IDs 1, 4, 5, 8-11 are
// armour piercing or explosive), 12-22 cannons, 23-26 artillery, 27-39 missiles, 40-42 grenade
// launchers; 255 = empty entry. A button fires every weapon of the active group with its mode:
// IN_ATTACK mode 1, IN_ATTACK2 mode 0 (static RE; run 144912: bot-bought MG mode 1, cannon mode 0,
// matching the user's observation that IN_ATTACK fires the MG). Artillery is never chosen.
namespace EmpiresVehicleInternal
{
void ReadVehicleWeapons(const CBotEmpires* bot, edict_t* turret, EmpiresVehicleBrain& v)
{
	v.weaponsKnown = false;
	v.weaponMgPure = v.weaponAntiInfMgPure = v.weaponMgMixed = v.weaponHeavyInf = v.weaponArmour = 0;
	v.weaponMgLeft = v.weaponAntiInfMgLeft = false;
	v.weaponHeavyPresent = v.weaponHeavyLeft = false;
	v.weaponCannonLeft = v.weaponMissileLeft = false;
	v.weaponActiveCannonLoaded = v.weaponActiveMissileLoaded = false;
	v.weaponHeavyTotal = 0;
	v.weaponSummary[0] = '\0';
	std::int32_t weapons[8], ammo[8], clips[8];
	std::uint8_t modes[8], groups[48];
	if (turret == nullptr || !ReadTurretArray(turret, "m_iWeapon", weapons) ||
		!ReadTurretArray(turret, "m_iWeaponAmmo", ammo) || !ReadTurretArray(turret, "m_iWeaponClips", clips) ||
		!ReadTurretArray(turret, "m_bWeaponMode", modes) || !ReadTurretArray(turret, "m_bWeaponGroup", groups))
		return;
	const int group = EmpiresVehicleReadInt(bot, turret, "m_iGroup", -1);
	// 3.10f: fire masks of the active group, ammo across all groups (standing in group 2 hid the
	// group-1 missiles and could start an ammo trip with missiles left).
	const EmpiresVehicleAim::TurretWeaponSummary sum =
		EmpiresVehicleAim::SummarizeTurretWeapons(weapons, ammo, clips, modes, groups, group, IN_ATTACK, IN_ATTACK2);
	if (!sum.valid)
		return;
	std::size_t used = 0;
	for (int i = 0; i < 8; ++i)
	{
		const int id = weapons[i];
		if (id < 0 || id > 42 || !groups[i * 6 + group] || used >= sizeof(v.weaponSummary))
			continue;
		const int n = snprintf(v.weaponSummary + used, sizeof(v.weaponSummary) - used, "%s%d:%s:%d/%d",
			used ? "," : "", id, modes[i] ? "a1" : "a2", ammo[i], clips[i]);
		if (n > 0)
			used += static_cast<std::size_t>(n);
	}
	v.weaponMgPure = sum.mgPure;
	v.weaponAntiInfMgPure = sum.antiInfMgPure;
	v.weaponMgMixed = sum.mgMixed;
	v.weaponHeavyInf = sum.heavyInf;
	v.weaponArmour = sum.armour;
	v.weaponMgLeft = sum.activeMgLeft;
	v.weaponAnyMgLeft = sum.anyMgLeft;
	v.weaponAntiInfMgLeft = sum.anyAntiInfMgLeft;
	v.weaponHeavyPresent = sum.heavyPresent;
	v.weaponHeavyLeft = sum.heavyLeft;
	v.weaponHeavyTotal = sum.heavyTotal;
	v.weaponCannonLeft = sum.cannonLeft;
	v.weaponMissileLeft = sum.missileLeft;
	v.weaponActiveCannonLoaded = sum.activeCannonLoaded;
	v.weaponActiveMissileLoaded = sum.activeMissileLoaded;
	v.activeCannonWeaponId = sum.activeCannonWeaponId;
	v.activeMissileWeaponId = sum.activeMissileWeaponId;
	v.weaponGroup = group;
	v.weaponGroupCount = sum.weaponGroupCount;
	v.weaponsKnown = true;
}

// 3.10f: the vehicle carries a missile launcher (weapon IDs 27-39) in any group.
bool VehicleCarriesMissile(edict_t* turret)
{
	std::int32_t weapons[8];
	if (turret == nullptr || !ReadTurretArray(turret, "m_iWeapon", weapons))
		return false;
	for (int i = 0; i < 8; ++i)
	{
		if (weapons[i] >= 27 && weapons[i] <= 39)
			return true;
	}
	return false;
}
} // namespace EmpiresVehicleInternal

int EmpiresVehicleReadPassenger0(const CBotEmpires* bot, const edict_t* vehicle)
{
	if (bot == nullptr || vehicle == nullptr || vehicle->IsFree())
		return -1;
	int driver = -1;
	if (!bot->readEmpiresEntityHandleProperty(vehicle, "m_hPassengers", 0, driver))
		return -1;
	return driver;
}

int EmpiresVehiclePlayerVehicle(const CBotEmpires* bot, const edict_t* player)
{
	if (player == nullptr || player->IsFree() || gpGlobals == nullptr)
		return -1;
	int index = -1;
	if (bot != nullptr)
	{
		if (!bot->readEmpiresWeaponHandleProperty(player, "m_hVehicle", index))
			return -1;
	}
	else if (edict_t* mutP = const_cast<edict_t*>(player);
		mutP->GetUnknown() != nullptr && mutP->GetNetworkable() != nullptr)
	{
		CBaseEntity* base = mutP->GetUnknown()->GetBaseEntity();
		ServerClass* sc = mutP->GetNetworkable()->GetServerClass();
		static const ServerClass* s_vehClass = nullptr;
		static unsigned int s_vehOff = 0;
		if (sc != nullptr && sc != s_vehClass)
		{
			s_vehClass = sc;
			s_vehOff = 0;
			if (!UTIL_FindSendPropInfo(sc, "m_hVehicle", &s_vehOff))
				s_vehOff = 0;
		}
		if (base == nullptr || s_vehOff == 0)
			return -1;
		const unsigned int raw = *reinterpret_cast<const unsigned int*>(reinterpret_cast<const char*>(base) + s_vehOff);
		index = static_cast<int>(raw & 0xfffu);
	}
	else
		return -1;
	// An empty handle reads as entry 4095 (INVALID_EHANDLE low bits).
	if (index <= 0 || index >= gpGlobals->maxEntities)
		return -1;
	return index;
}

bool EmpiresVehicleAlive(const CBotEmpires* bot, const edict_t* vehicle);

namespace EmpiresVehicleInternal
{
bool DebugBuildVehicles();

bool IsArtilleryChassis(int chassis)
{
	return chassis == 4 || chassis == 12;
}

// Wave 4b: Tracks total vehicles bought per team during the current match so the team's
// very first vehicle skips random buy-roll rejection for determinism.
int s_teamVehiclesBought[4] = { 0, 0, 0, 0 };


TeamVehicleSaturation ScanTeamVehicleSaturation(const CBotEmpires* bot, int team, int fallbackTeamBots)
{
	TeamVehicleSaturation s;
	if (engine == nullptr || gpGlobals == nullptr)
	{
		s.totalPlayers = fallbackTeamBots;
		return s;
	}
	if (playerinfomanager != nullptr)
	{
		for (int i = 1; i <= gpGlobals->maxClients; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			IPlayerInfo* info = (e != nullptr && !e->IsFree()) ? playerinfomanager->GetPlayerInfo(e) : nullptr;
			if (info == nullptr || !info->IsConnected() || info->IsHLTV() || info->GetTeamIndex() != team ||
				EmpiresIsEngibot(e))
				continue;
			++s.totalPlayers;
			bool commander = false;
			if (!info->IsFakeClient() && CEmpiresMod::readCommanderFlag(e, commander) && commander)
				s.humanCommander = true;
		}
	}
	if (s.totalPlayers < fallbackTeamBots)
		s.totalPlayers = fallbackTeamBots;

	const char* ownCvClass = team == 2 ? "emp_nf_commander" : "emp_imp_commander";
	const int maxEnts = engine->GetEntityCount();
	for (int i = gpGlobals->maxClients + 1; i < maxEnts; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree())
			continue;
		const bool isCv = IsClass(e, ownCvClass);
		const bool isVeh = IsClass(e, "emp_vehicle");
		if (!isCv && !isVeh)
			continue;
		if (EmpiresVehicleReadInt(bot, e, "m_iTeamNum", -1) != team || !EmpiresVehicleAlive(bot, e))
			continue;
		const int ch = EmpiresVehicleReadInt(bot, e, "m_iChassis", -1);
		if (isCv || IsCommanderChassis(ch))
		{
			const int driverIdx = EmpiresVehicleReadPassenger0(bot, e);
			if (driverIdx >= 1 && driverIdx <= gpGlobals->maxClients && playerinfomanager != nullptr)
			{
				edict_t* de = engine->PEntityOfEntIndex(driverIdx);
				IPlayerInfo* dinfo = (de != nullptr && !de->IsFree()) ? playerinfomanager->GetPlayerInfo(de) : nullptr;
				if (dinfo != nullptr && dinfo->IsConnected() && !dinfo->IsFakeClient() && dinfo->GetTeamIndex() == team)
					s.humanCommander = true;
			}
			continue;
		}
		if (IsApcChassis(ch))
			s.hasAliveApc = true;
		else if (EmpiresVehicleLoadout::IsRefittableTankChassis(ch))
			++s.aliveCombatTanks;
		const int driverIdx = EmpiresVehicleReadPassenger0(bot, e);
		if (driverIdx >= 1 && driverIdx <= gpGlobals->maxClients && playerinfomanager != nullptr)
		{
			edict_t* de = engine->PEntityOfEntIndex(driverIdx);
			IPlayerInfo* dinfo = (de != nullptr && !de->IsFree()) ? playerinfomanager->GetPlayerInfo(de) : nullptr;
			if (dinfo != nullptr && dinfo->IsConnected() && !dinfo->IsFakeClient() &&
				!dinfo->IsDead() && dinfo->GetHealth() > 0 && dinfo->GetTeamIndex() == team)
				++s.humanDrivers;
		}
	}

	// Count any teammate bot already mid-purchase for an APC so two bots never buy simultaneous APCs.
	for (int i = 0; i < MAX_PLAYERS; ++i)
	{
		CBot* other = CBots::getBot(i);
		if (other == nullptr || !other->inUse() || other == bot || other->getTeam() != team)
			continue;
		const CBotEmpires* empOther = static_cast<const CBotEmpires*>(other);
		const EmpiresVehicleStage st = empOther->m_vehicle.stage;
		if ((st == EmpiresVehicleStage::BUYING || st == EmpiresVehicleStage::WAIT_SPAWN ||
			st == EmpiresVehicleStage::APPROACH) && empOther->m_vehicle.purchaseLoadout.isApc())
		{
			s.hasPendingApcBuyer = true;
			break;
		}
	}

	bool researchDone[EmpiresCommanderEconomy::kResearchItemCount] = {};
	const bool haveResearch = EmpiresReadTeamResearch(team, researchDone);
	const int boughtCount = (team >= 0 && team < 4) ? s_teamVehiclesBought[team] : 0;
	const float matchElapsed = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	s.needFirstApc = EmpiresVehicleLoadout::ShouldPrioritizeFirstApc(
		s.hasAliveApc, s.hasPendingApcBuyer,
		haveResearch && researchDone[EmpiresCommanderEconomy::kResearchApcSpawn],
		s.aliveCombatTanks, boughtCount, matchElapsed);
	return s;
}

} // namespace EmpiresVehicleInternal

bool EmpiresBotWantsVfSpawn(const CBotEmpires* bot, int team)
{
	if (bot == nullptr || bot->getEdict() == nullptr || !rcbot_empires_vehicles.GetBool())
		return false;
	const int client = engine != nullptr ? engine->IndexOfEdict(bot->getEdict()) : 0;
	if (client > 0 && EmpiresLawlietWantsApcBuy(team, client))
		return true;
	if (client > 0 && EmpiresLawlietBlocksVehicleEntry(team, client))
		return false;
	float pool = -1.0f;
	EmpiresTeamResources(team, pool);
	const float wages = EmpiresPlayerWages(bot->getEdict());
	const EmpiresTeamEconomy::TeamState& money = EmpiresTeamEconomy::Team(team);
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	const float reserve = EmpiresTeamEconomy::ActiveReserve(money, now);
	if (!EmpiresTeamEconomy::PurchaseAllowed(wages, pool, money.vehicleCost, reserve))
		return false;

	// Same driver quota as the vehicle buy path (TODO 5.24 / Wave 4b): includes living human
	// combat-vehicle drivers, total team size (bots + humans), >= 50% infantry floor, tiered
	// resource floors, and per-bot skip_infantry cooldown.
	constexpr float kClaimFor = 30.0f;
	static float s_vfSpawnClaim[RCBOT_MAXPLAYERS] = {};
	int botDrivers = 0;
	int teamBots = 1;
	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		CBot* other = CBots::getBot(slot);
		if (other == nullptr || other == bot || !other->inUse() || other->getEdict() == nullptr ||
			CClassInterface::getTeam(other->getEdict()) != team)
			continue;
		const CBotEmpires* empOther = static_cast<const CBotEmpires*>(other);
		++teamBots;
		if (empOther->m_vehicle.stage != EmpiresVehicleStage::NONE && !empOther->m_vehicle.billNye)
			++botDrivers;
		else if (s_vfSpawnClaim[slot] > 0.0f && now - s_vfSpawnClaim[slot] < kClaimFor)
			++botDrivers;
	}
	const TeamVehicleSaturation sat = ScanTeamVehicleSaturation(bot, team, teamBots);
	const bool explicitTestForcing =
		(rcbot_empires_vehicle_debug_buy.GetBool() && DebugBuildVehicles()) ||
		rcbot_empires_vehicle_debug_team.GetInt() > 0 ||
		rcbot_empires_commander_first.GetInt() == 5;
	const int boughtCount = (team >= 0 && team < 4) ? s_teamVehiclesBought[team] : 0;
	if (now < bot->m_vehicle.buyRollCooldownUntil && !sat.needFirstApc && !explicitTestForcing && boughtCount > 0)
		return false;

	const EmpiresVehicleLoadout::VehicleResourceTierDecision tierEval =
		EmpiresVehicleLoadout::EvaluateVehicleResourceTiers(
			pool, wages, money.vehicleCost, reserve,
			rcbot_empires_vehicle_min_res.GetFloat(),
			rcbot_empires_vehicle_heavy_min_res.GetFloat(),
			sat.humanCommander, EmpiresTeamDirectorBaseAlertActive(team), sat.needFirstApc, boughtCount <= 0);
	if (!tierEval.allowCombatTank && !tierEval.apcOnlyException)
		return false;

	if (!EmpiresTeamEconomy::CanAddVehicleDriver(
			sat.totalPlayers, botDrivers, sat.humanDrivers,
			rcbot_empires_vehicle_drivers.GetInt(), pool, sat.needFirstApc))
		return false;
	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
		if (CBots::getBot(slot) == bot)
			s_vfSpawnClaim[slot] = now;
	return true;
}

bool EmpiresVehicleExceedsSpeed(edict_t* vehicle, float limit)
{
	if (vehicle == nullptr || vehicle->IsFree() || vehicle->GetUnknown() == nullptr)
		return false;
	CBaseEntity* entity = vehicle->GetUnknown()->GetBaseEntity();
	const datamap_t* map = entity != nullptr ? CBaseEntity_GetDataDescMap(entity) : nullptr;
	const unsigned offset = UTIL_FindInDataMap(map, "m_vecVelocity");
	if (offset == 0)
		return false;
	const Vector& velocity = *reinterpret_cast<const Vector*>(reinterpret_cast<const char*>(entity) + offset);
	return velocity.Length2D() > limit;
}

// Seconds left of a scout stun (DisableVehicle 0x696ee0: penalty end +0x954); unknown binary: full heat only.
float EmpiresVehicleStunLeft(edict_t* vehicle)
{
	if (vehicle == nullptr || vehicle->IsFree() || vehicle->GetUnknown() == nullptr || gpGlobals == nullptr)
		return 0.0f;
	const CBaseEntity* base = vehicle->GetUnknown()->GetBaseEntity();
	if (base != nullptr && EmpiresBinaryOffsetsTrusted())
	{
		const float left = *reinterpret_cast<const float*>(reinterpret_cast<const char*>(base) + 0x954) - gpGlobals->curtime;
		return std::isfinite(left) && left > 0.0f && left <= 30.0f ? left : 0.0f;
	}
	float heat = 0.0f;
	return ReadEntityFloat(vehicle, "m_flVehicleHeat", heat) && heat >= 90.0f ? 5.0f : 0.0f;
}

bool EmpiresVehicleAlive(const CBotEmpires* bot, const edict_t* vehicle)
{
	if (vehicle == nullptr || vehicle->IsFree())
		return false;
	float health = 1.0f;
	if (ReadEntityFloat(vehicle, "m_flTotalHealth", health) && health <= 0.0f)
		return false;
	return true;
}

bool EmpiresVehicleIsWreck(const edict_t* vehicle)
{
	if (vehicle == nullptr || vehicle->IsFree() || vehicle->GetClassName() == nullptr ||
		std::strcmp(vehicle->GetClassName(), "emp_vehicle") != 0)
		return false;
	return !EmpiresVehicleAlive(nullptr, vehicle);
}

namespace EmpiresVehicleInternal
{
// Hits world and entities, never players (they move out of the way).

// Fire line: everything solid except the shooter, his vehicle and players
// (they step aside); the target itself counts as a hit.
class FireLineFilter : public CTraceFilter
{
public:
	FireLineFilter(edict_t* self, edict_t* vehicle, edict_t* target) : m_self(self), m_vehicle(vehicle), m_target(target) {}
	bool ShouldHitEntity(IHandleEntity* handle, int) override
	{
		if (handle == nullptr)
			return false;
		if (staticpropmgr != nullptr && staticpropmgr->IsStaticProp(handle))
			return true;
		IServerUnknown* unknown = static_cast<IServerUnknown*>(handle);
		IServerNetworkable* networkable = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
		edict_t* edict = networkable != nullptr ? networkable->GetEdict() : nullptr;
		if (edict == nullptr || gpGlobals == nullptr)
			return true;
		if (edict == m_self || edict == m_vehicle)
			return false;
		const int index = engine->IndexOfEdict(edict);
		if (edict != m_target)
		{
			const char* cls = edict->GetClassName();
			// The game's ShouldCollide ignores resource points (RE engineer.md); the volume under a
			// refinery blocked every close shot at it (run 125722: blocker=emp_resource_point at 524 HU).
			// emp_eng_restrict and emp_comm_restrict are invisible no-build brushes that do not block
			// projectiles (run 20261121-105411: emp_eng_restrict; run 20261206-162152 on emp_rainbowroad:
			// 271x fire-blocked frac=0.00 by emp_comm_restrict covering the whole bridge).
			if (cls != nullptr && (std::strcmp(cls, "emp_resource_point") == 0 ||
				std::strcmp(cls, "emp_eng_restrict") == 0 ||
				std::strcmp(cls, "emp_comm_restrict") == 0 ||
				std::strcmp(cls, "emp_cap_point") == 0 ||
				std::strncmp(cls, "trigger_", 8) == 0))
				return false;
			if (cls != nullptr && std::strncmp(cls, "emp_building_", 13) == 0 &&
				(std::strstr(cls, "physbox") != nullptr || std::strstr(cls, "panel") != nullptr))
				return false;
			if (const ICollideable* col = edict->GetCollideable())
			{
				if (col->GetCollisionGroup() == COLLISION_GROUP_VEHICLE_CLIP ||
					col->GetSolid() == SOLID_NONE ||
					(col->GetSolidFlags() & (FSOLID_NOT_SOLID | FSOLID_TRIGGER)) != 0)
					return false;
			}
			// Our own turret surrounds the eye; every shot started inside it
			// (run 20261120-201110: heavy BE tanks, 18x fire-blocked frac=0.00
			// by their own emp_tank_turret, refinery never shot).
			if (cls != nullptr && m_vehicle != nullptr && std::strcmp(cls, "emp_tank_turret") == 0 &&
				Dist2D(CBotGlobals::entityOrigin(edict), CBotGlobals::entityOrigin(m_vehicle)) < 300.0f)
				return false;
		}
		return edict == m_target || index <= 0 || index > gpGlobals->maxClients;
	}

private:
	edict_t* m_self;
	edict_t* m_vehicle;
	edict_t* m_target;
};

Vector EntityCenter(edict_t* e);

// why (optional): "world" / "entity" / "" plus fraction and blocking entity index for diagnosis.
// Diagnosis (rcbot_empires_vehicle_shell_trace): follows cannon shells/missiles and logs their
// last seen position when they disappear, with the distance to the target box.
void TraceShells(int userId, edict_t* target)
{
	struct Tracked { int index = -1; int serial = -1; Vector first; Vector last; const char* cls = ""; };
	static Tracked tracked[64];
	if (gpGlobals == nullptr || engine == nullptr)
		return;
	for (Tracked& t : tracked)
	{
		if (t.index < 0)
			continue;
		edict_t* e = engine->PEntityOfEntIndex(t.index);
		if (e != nullptr && !e->IsFree() && e->m_NetworkSerialNumber == t.serial)
		{
			t.last = CBotGlobals::entityOrigin(e);
			continue;
		}
		Vector mins(0, 0, 0), maxs(0, 0, 0);
		if (target != nullptr && !target->IsFree() && target->GetCollideable() != nullptr)
			target->GetCollideable()->WorldSpaceSurroundingBounds(&mins, &maxs);
		const float dx = (std::max)((std::max)(mins.x - t.last.x, t.last.x - maxs.x), 0.0f);
		const float dy = (std::max)((std::max)(mins.y - t.last.y, t.last.y - maxs.y), 0.0f);
		const float dz = (std::max)((std::max)(mins.z - t.last.z, t.last.z - maxs.z), 0.0f);
		const Vector flight = t.last - t.first;
		RCBOT_DIAG("[RCBOT2] vehicle shell-end userid=%d class=%s from=(%.0f %.0f %.0f) at=(%.0f %.0f %.0f) flight_yaw=%.1f "
			"target=%d target_yaw=%.1f box_dist=%.0f\n", userId, t.cls, t.first.x, t.first.y, t.first.z, t.last.x, t.last.y,
			t.last.z, RAD2DEG(std::atan2(flight.y, flight.x)), target != nullptr ? engine->IndexOfEdict(target) : -1,
			target != nullptr ? YawTo(t.first, EntityCenter(target)) : 0.0f, std::sqrt(dx * dx + dy * dy + dz * dz));
		t.index = -1;
	}
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
			continue;
		const char* cls = e->GetClassName();
		if (std::strstr(cls, "shell") == nullptr && std::strstr(cls, "cannon") == nullptr &&
			std::strstr(cls, "missile") == nullptr)
			continue;
		bool known = false;
		Tracked* slot = nullptr;
		for (Tracked& t : tracked)
		{
			if (t.index == i && t.serial == e->m_NetworkSerialNumber)
				known = true;
			else if (t.index < 0 && slot == nullptr)
				slot = &t;
		}
		if (!known && slot != nullptr)
		{
			slot->index = i;
			slot->serial = e->m_NetworkSerialNumber;
			slot->last = CBotGlobals::entityOrigin(e);
			slot->first = slot->last;
			slot->cls = cls;
		}
	}
}

namespace
{
bool BuildBuildingAimObbFromEdict(edict_t* e, EmpiresVehicleAim::BuildingAimObb& out)
{
	if (e == nullptr || e->IsFree())
		return false;
	const char* cls = e->GetClassName();
	if (!EmpiresVehicleAim::IsMultiPointBuildingClass(cls))
		return false;
	ICollideable* col = e->GetCollideable();
	if (col == nullptr)
		return false;
	const Vector colOrigin = col->GetCollisionOrigin();
	const QAngle colAngles = col->GetCollisionAngles();
	const Vector obbMins = col->OBBMins();
	const Vector obbMaxs = col->OBBMaxs();
	if (!(obbMaxs.x > obbMins.x) || !(obbMaxs.y > obbMins.y) || !(obbMaxs.z > obbMins.z))
		return false;
	Vector wMins(0, 0, 0), wMaxs(0, 0, 0);
	col->WorldSpaceSurroundingBounds(&wMins, &wMaxs);
	const Vector center = EntityCenter(e);
	out.className = cls;
	out.originX = colOrigin.x;
	out.originY = colOrigin.y;
	out.originZ = colOrigin.z;
	out.pitchDeg = colAngles.x;
	out.yawDeg = colAngles.y;
	out.rollDeg = colAngles.z;
	out.obbMinX = obbMins.x;
	out.obbMinY = obbMins.y;
	out.obbMinZ = obbMins.z;
	out.obbMaxX = obbMaxs.x;
	out.obbMaxY = obbMaxs.y;
	out.obbMaxZ = obbMaxs.z;
	out.primaryCenter = { center.x, center.y, center.z };
	out.hasPrimaryCenter = true;
	out.worldMinZ = wMins.z;
	out.worldMaxZ = wMaxs.z;
	out.hasWorldBounds = (wMaxs.z > wMins.z);
	return true;
}
} // namespace

// Shared sight-line check honoring world brushes, prop_static (rocks/trees/crates), prop_dynamic,
// built map models, wrecks, solid engineer walls, and buildings (excluding vehicle physboxes/panels).
bool VehicleSightLineClear(const edict_t* vehicle, const Vector& from, const Vector& to)
{
	if (enginetrace == nullptr)
		return false;
	constexpr int kSightMask = MASK_SHOT | CONTENTS_GRATE;
	trace_t hit;
	Ray_t ray;
	ray.Init(from, to);
	CVehicleSightFilter filter(vehicle, false, true);
	enginetrace->TraceRay(ray, kSightMask, &filter, &hit);
	return !hit.startsolid && !hit.allsolid && hit.fraction > 0.97f;
}

// Single shared target sight & 3D aimpoint resolution contract for push-hold validation, target
// acquisition (inSight), fire-line validation, and cannon aiming.
// For buildings (emp_building_*), evaluates deterministic inward-inset OBB candidates (EntityCenter
// first) via CVehicleSightFilter so an occluded center never hides an exposed upper/side hull, and
// returns the exact visible 3D aimpoint so weapons never fire at the occluded center.
bool ResolveVehicleTargetSightPoint(const edict_t* vehicle, const Vector& eye, edict_t* target,
	Vector& outAim, int* outSector)
{
	if (enginetrace == nullptr || target == nullptr || target->IsFree())
		return false;
	constexpr int kSightMask = MASK_SHOT | CONTENTS_GRATE;
	CBaseEntity* targetBase = target->GetUnknown() != nullptr ? target->GetUnknown()->GetBaseEntity() : nullptr;
	CVehicleSightFilter filter(vehicle, false, true);
	auto pointClear = [&](const Vector& pt) -> bool {
		trace_t hit;
		Ray_t ray;
		ray.Init(eye, pt);
		enginetrace->TraceRay(ray, kSightMask, &filter, &hit);
		if (hit.startsolid || hit.allsolid)
			return false;
		return hit.fraction > 0.97f ||
			(hit.m_pEnt != nullptr && targetBase != nullptr && hit.m_pEnt == targetBase);
	};

	EmpiresVehicleAim::BuildingAimObb obb;
	if (BuildBuildingAimObbFromEdict(target, obb))
	{
		EmpiresVehicleAim::AimPoint3D chosen;
		if (EmpiresVehicleAim::SelectVisibleBuildingAimPoint(
				obb,
				[&](const EmpiresVehicleAim::AimPoint3D& p) { return pointClear(Vector(p.x, p.y, p.z)); },
				chosen, outSector))
		{
			outAim = Vector(chosen.x, chosen.y, chosen.z);
			return true;
		}
		return false;
	}

	const Vector center = EntityCenter(target);
	if (!pointClear(center))
		return false;
	outAim = center;
	if (outSector != nullptr)
		*outSector = EmpiresVehicleAim::BUILDING_AIM_CENTER;
	return true;
}

bool HasClearFireLine(edict_t* self, edict_t* vehicle, const Vector& eye, edict_t* target,
	const char** why, float* fraction, int* blocker, Vector* end,
	bool projectileCollision, const Vector* aimPointOverride)
{
	if (enginetrace == nullptr || target == nullptr || target->IsFree())
		return false;
	trace_t hit;
	Ray_t ray;
	const Vector centre = aimPointOverride != nullptr ? *aimPointOverride : EntityCenter(target);
	if (end != nullptr)
		*end = centre;
	ray.Init(eye, centre);
	// Binary verified (server_srv.so): CEmpShell::PhysicsSolidMaskForEntity (0x3aafc0),
	// CEmpBaseMissile::PhysicsSolidMaskForEntity (0x615110), AND CEmpBaseCombatCharacter::FireBullet
	// (0x38832d, mask 0x4600400b) all include CONTENTS_GRATE (0x8) — grates/fences block all three.
	(void)projectileCollision;
	const int traceMask = MASK_SHOT | CONTENTS_GRATE;
	CTraceFilterWorldOnly worldFilter;
	enginetrace->TraceRay(ray, traceMask, &worldFilter, &hit);
	if (hit.startsolid || hit.allsolid || hit.fraction <= 0.97f)
	{
		if (why != nullptr)
			*why = "world";
		if (fraction != nullptr)
			*fraction = hit.fraction;
		return false;
	}
	FireLineFilter entities(self, vehicle, target);
	enginetrace->TraceRay(ray, traceMask, &entities, &hit);
	const bool clear = !hit.startsolid && !hit.allsolid && (hit.fraction > 0.97f ||
		(target->GetUnknown() != nullptr && hit.m_pEnt == target->GetUnknown()->GetBaseEntity()));
	if (!clear)
	{
		if (why != nullptr)
			*why = "entity";
		if (fraction != nullptr)
			*fraction = hit.fraction;
		if (blocker != nullptr && hit.m_pEnt != nullptr)
		{
			edict_t* e = servergameents != nullptr ? servergameents->BaseEntityToEdict(hit.m_pEnt) : nullptr;
			*blocker = e != nullptr ? engine->IndexOfEdict(e) : -1;
		}
	}
	return clear;
}


// Own entity rules: the shared CTraceFilterSimple/StandardFilterRules in
// navmesh/util/UtilTrace.cpp rejects every entity when the mask contains
// CONTENTS_MONSTER (MASK_SOLID does), so a planner using it saw only world
// geometry and drove into props and vehicles (obstacle runs 20261119-1304..1308).
class VehicleManeuverTraceFilter : public CTraceFilter
{
public:
	VehicleManeuverTraceFilter(const edict_t* driver, const edict_t* vehicle, const Vector& origin,
		const int* passable = nullptr)
		: m_driver(driver), m_vehicle(vehicle), m_origin(origin), m_passable(passable) {}

	bool ShouldHitEntity(IHandleEntity* handle, int contentsMask) override
	{
		if (handle == nullptr)
			return false;
		if (staticpropmgr != nullptr && staticpropmgr->IsStaticProp(handle))
			return true; // rocks, posts, crates baked into the map
		IServerUnknown* unknown = static_cast<IServerUnknown*>(handle);
		IServerNetworkable* networkable = unknown->GetNetworkable();
		edict_t* entity = networkable != nullptr ? networkable->GetEdict() : nullptr;
		if (entity == nullptr || entity == m_driver || entity == m_vehicle || entity->IsFree())
			return false;
		ICollideable* collide = entity->GetCollideable();
		if (collide == nullptr || collide->GetSolid() == SOLID_NONE ||
			(collide->GetSolidFlags() & (FSOLID_NOT_SOLID | FSOLID_TRIGGER)) != 0)
			return false;
		const int index = engine->IndexOfEdict(entity);
		if (gpGlobals != nullptr && index >= 1 && index <= gpGlobals->maxClients)
			return false; // infantry moves out of the way or is run over
		for (int k = 0; m_passable != nullptr && k < kManeuverPassableSlots; ++k)
			if (m_passable[k] == index)
				return false;
		const char* classname = entity->GetClassName();
		if (classname != nullptr)
		{
			if (std::strncmp(classname, "trigger_", 8) == 0 ||
				std::strncmp(classname, "emp_comm_restrict", 17) == 0 ||
				std::strncmp(classname, "emp_eng_restrict", 16) == 0 ||
				std::strcmp(classname, "emp_resource_point") == 0) // driven over at 483-505 HU/s (VF runs 1336, 1357)
				return false;
			if ((std::strcmp(classname, "emp_eng_map_brush") == 0 ||
				std::strcmp(classname, "emp_eng_map_model") == 0) &&
				!RCBotNavMesh::IsBuiltEmpiresMapObject(entity))
				return false;
			// Our own rotating gun sits on the hull; other vehicles' turrets
			// stand on a hull the trace hits anyway.
			if (std::strcmp(classname, "emp_tank_turret") == 0 &&
				Dist2D(CBotGlobals::entityOrigin(entity), m_origin) < 300.0f)
				return false;
		}
		return CGameRulesShouldCollide(COLLISION_GROUP_VEHICLE, collide->GetCollisionGroup());
	}

private:
	const edict_t* m_driver;
	const edict_t* m_vehicle;
	Vector m_origin;
	const int* m_passable;
};

// Sample the forward hull during the straight exit for diagnostics. The
// normal exit checks only ground and world clearance and keeps its controls.
// Returns the class of what the hull touches ahead ("" = nothing).
const char* LogFactoryExitHull(int userId, edict_t* driver, edict_t* vehicle, const Vector& origin, float heading, float look,
	const char* label, float* outNormalZ, bool* outDidHit, Vector* outHitNormal, Vector* outHitPos, int chassis)
{
	if (outNormalZ != nullptr)
		*outNormalZ = 1.0f;
	if (outDidHit != nullptr)
		*outDidHit = false;
	if (outHitNormal != nullptr)
		*outHitNormal = Vector(0, 0, 0);
	if (outHitPos != nullptr)
		*outHitPos = Vector(0, 0, 0);
	const ICollideable* hull = vehicle->GetCollideable();
	if (hull == nullptr || enginetrace == nullptr || servergameents == nullptr)
		return "";
	const Vector mins = hull->OBBMins();
	const Vector maxs = hull->OBBMaxs();
	Ray_t ray;
	ray.Init(origin + Vector(0, 0, 80), origin - Vector(0, 0, 180));
	CTraceFilterWorldOnly world;
	trace_t floor;
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &world, &floor);
	if (floor.startsolid || floor.fraction >= 1.0f)
		return "";
	const float bottom = (std::max)(mins.z, floor.endpos.z - origin.z + 30.0f);
	const float top = chassis >= 0 ?
		EmpiresVehicleClearance::HullSweepTopFromOrigin(chassis, floor.endpos.z - origin.z, maxs.z, bottom) :
		maxs.z;
	if (bottom >= top)
		return "";
	// Use the same cross-section as the maneuver sweep. The hull faces local +Y.
	const Vector axis = YawDir(heading);
	const Vector side(axis.y, -axis.x, 0);
	const Vector center = origin + side * (0.5f * (mins.x + maxs.x));
	const float extent = (maxs.x - mins.x) * 0.5f / (std::fabs(axis.x) + std::fabs(axis.y));
	ray.Init(center + axis * (0.5f * (mins.y + maxs.y)), center + axis * (maxs.y + look),
		Vector(-extent, -extent, bottom), Vector(extent, extent, top));
	VehicleManeuverTraceFilter filter(driver, vehicle, origin);
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_SOLID, &filter, &hit);
	if (outDidHit != nullptr)
		*outDidHit = hit.startsolid || hit.fraction < 1.0f;
	if (outNormalZ != nullptr && (hit.startsolid || hit.fraction < 1.0f))
		*outNormalZ = hit.startsolid ? 0.0f : hit.plane.normal.z;
	if (outHitNormal != nullptr && (hit.startsolid || hit.fraction < 1.0f))
		*outHitNormal = hit.startsolid ? Vector(0, 0, 0) : hit.plane.normal;
	if (outHitPos != nullptr && (hit.startsolid || hit.fraction < 1.0f))
		*outHitPos = hit.endpos;
	edict_t* blocker = hit.m_pEnt != nullptr ? servergameents->BaseEntityToEdict(hit.m_pEnt) : nullptr;
	const bool hitWorld = blocker == nullptr || engine->IndexOfEdict(blocker) == 0;
	const Vector at = hitWorld ? hit.endpos : CBotGlobals::entityOrigin(blocker); // worldspawn origin is 0 0 0
	const char* classname = blocker != nullptr ? blocker->GetClassName() : nullptr;
	// surface "**studio**" = static prop (palm, rock); otherwise brush/displacement geometry.
	RCBOT_DIAG("[RCBOT2] vehicle %s hull userid=%d blocker=%d class=%s at=(%.0f %.0f %.0f) "
		"fraction=%.3f startsolid=%d normal_z=%.2f surface=%s\n", label, userId,
		blocker != nullptr ? engine->IndexOfEdict(blocker) : -1,
		classname != nullptr ? classname : (hit.DidHit() ? "geometry" : "none"), at.x, at.y, at.z,
		hit.fraction, hit.startsolid ? 1 : 0, hit.startsolid ? -2.0f : hit.plane.normal.z,
		hit.surface.name != nullptr ? hit.surface.name : "-");
	return classname != nullptr ? classname : (hit.DidHit() ? "geometry" : "");
}

// Planner cost, summed over all vehicles and logged every 10 s as
// "vehicle maneuver-perf" while the local maneuver selection is enabled.
ManeuverPerf g_maneuverPerf;
int g_maneuverTick = -1;
int g_maneuverTickCalls = 0;

// Test-only obstacle on a driver's route (rcbotd empires_vehicle_obstacle). The
// command arms it; the first driver of NF Light/BE AFV with a long enough route
// ahead and at least entrySpeed gets the prop placed `ahead` along its route.
VehicleObstacleTest g_obstacleTest;

// Test-only (rcbotd empires_test_exit_block <userid>, TODO 5.29): box the bot's vehicle in
// with solid barriers around its hull so every exit point is blocked, then make it get out.
int ExitBlockSurround(edict_t* vehicle)
{
	ICollideable* hull = vehicle != nullptr ? vehicle->GetCollideable() : nullptr;
	if (hull == nullptr || servertools == nullptr || servergameents == nullptr)
		return 0;
	static const char* kModel = "models/props/concretebarrier.mdl"; // 224 x 26 x 54
	engine->PrecacheModel(kModel, true);
	const matrix3x4_t& toWorld = hull->CollisionToWorldTransform();
	const Vector mins = hull->OBBMins();
	const Vector maxs = hull->OBBMaxs();
	int placed = 0;
	for (const float margin : {20.0f, 60.0f}) // exit points lie ~35 outside the hull (run 144340)
	{
		const float x0 = mins.x - margin, x1 = maxs.x + margin, y0 = mins.y - margin, y1 = maxs.y + margin;
		const Vector corners[5] = {Vector(x0, y0, mins.z), Vector(x1, y0, mins.z), Vector(x1, y1, mins.z),
			Vector(x0, y1, mins.z), Vector(x0, y0, mins.z)};
		for (int edge = 0; edge < 4; ++edge)
		{
			Vector a, b;
			VectorTransform(corners[edge], toWorld, a);
			VectorTransform(corners[edge + 1], toWorld, b);
			const float length = Dist2D(a, b);
			const int count = (std::max)(1, static_cast<int>(std::ceil(length / 200.0f)));
			char angles[64];
			snprintf(angles, sizeof(angles), "0 %.1f 0", YawTo(a, b));
			for (int i = 0; i < count; ++i)
			{
				for (int layer = 0; layer < 3; ++layer)
				{
					Vector at = a + (b - a) * ((i + 0.5f) / count);
					at.z = a.z + 54.0f * layer;
					CBaseEntity* entity = servertools->CreateEntityByName("prop_dynamic");
					if (entity == nullptr)
						continue;
					servertools->SetKeyValue(entity, "model", kModel);
					servertools->SetKeyValue(entity, "solid", "6");
					servertools->SetKeyValue(entity, "angles", angles);
					servertools->SetKeyValue(entity, "origin", at);
					servertools->DispatchSpawn(entity);
					++placed;
				}
			}
		}
	}
	return placed;
}

// Places the armed obstacle `ahead` along the driver's remaining route and
// then reports how the driver gets past it: "vehicle obstacle placed",
// then "passed", "timeout" (45 s) or "abort" (driver left the vehicle).
void ObstacleTestTick(EmpiresVehicleBrain& v, int userId, edict_t* vehicle, int chassis, const Vector& origin,
	float speed, float forwardSpeed, float now)
{
	VehicleObstacleTest& t = g_obstacleTest;
	if (t.armed && !t.active &&
		(EmpiresVehicleLoadout::IsRefittableTankChassis(chassis) || IsApcChassis(chassis) ||
		 std::strcmp(t.model, "emp_eng_walls") == 0) &&
		!v.commanderCV && !IsCommanderChassis(chassis) && v.route.size() >= 2 &&
		v.routeIndex < v.route.size() && forwardSpeed >= t.entrySpeed && servertools != nullptr)
	{
		// Walk the route from the vehicle to the point `ahead`.
		Vector from = origin;
		float left = t.ahead;
		bool found = false;
		Vector at = origin;
		Vector dir = Vector(1, 0, 0);
		for (std::size_t k = v.routeIndex; k < v.route.size(); ++k)
		{
			Vector seg = v.route[k] - from;
			seg.z = 0.0f;
			const float length = seg.Length2D();
			if (length > 1.0f && length >= left)
			{
				dir = seg / length;
				at = from + dir * left;
				// Room behind the obstacle so "passed" can trigger on this route.
				float after = length - left;
				for (std::size_t m = k + 1; m < v.route.size(); ++m)
					after += Dist2D(v.route[m - 1], v.route[m]);
				found = after >= 400.0f;
				break;
			}
			left -= length;
			from = v.route[k];
		}
		if (!found)
			return; // try again on a later tick with a longer route ahead
		at += Vector(-dir.y, dir.x, 0.0f) * t.lateral;
		Ray_t ray;
		ray.Init(at + Vector(0, 0, 120), at - Vector(0, 0, 400));
		CTraceFilterWorldOnly world;
		trace_t hit;
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &world, &hit);
		if (hit.fraction >= 1.0f || hit.startsolid)
			return;
		at = hit.endpos;
		t.armed = false;
		// "emp_eng_walls" instead of a model: a freshly placed, unfinished engineer wall piece across the route.
		const bool engineerWall = std::strcmp(t.model, "emp_eng_walls") == 0;
		if (!engineerWall)
			engine->PrecacheModel(t.model, true);
		CBaseEntity* entity = servertools->CreateEntityByName(engineerWall ? "emp_eng_walls" : "prop_dynamic");
		if (entity == nullptr)
		{
			RCBOT_DIAG("[RCBOT2] vehicle obstacle abort userid=%d reason=create-failed\n", userId);
			return;
		}
		char angles[64];
		// Barrier model: long side along local X; wall piece: along local Y.
		snprintf(angles, sizeof(angles), "0 %.1f 0", YawTo(Vector(0, 0, 0), dir) + (engineerWall ? 0.0f : 90.0f));
		if (!engineerWall)
		{
			servertools->SetKeyValue(entity, "model", t.model);
			servertools->SetKeyValue(entity, "solid", "6");
		}
		servertools->SetKeyValue(entity, "angles", angles);
		// A wall piece's origin is one end of its 256 units; Spawn() takes team and model from the building name.
		servertools->SetKeyValue(entity, "origin", engineerWall ? at - Vector(-dir.y, dir.x, 0.0f) * 128.0f : at);
		if (engineerWall)
			servertools->SetKeyValue(entity, "classname", chassis < 7 ? "emp_building_nf_wall" : "emp_building_imp_wall");
		servertools->DispatchSpawn(entity);
		if (engineerWall)
			servertools->SetKeyValue(entity, "classname", "emp_eng_walls");
		edict_t* prop = servergameents != nullptr ? servergameents->BaseEntityToEdict(entity) : nullptr;
		Vector mins(0, 0, 0);
		Vector maxs(0, 0, 0);
		int solid = -1;
		float depth = 0.0f;
		if (prop != nullptr && prop->GetCollideable() != nullptr)
		{
			ICollideable* c = prop->GetCollideable();
			mins = c->OBBMins();
			maxs = c->OBBMaxs();
			solid = static_cast<int>(c->GetSolid());
			// Yaw = route + 90: the model's local Y lies along the route.
			depth = engineerWall ? (std::max)(std::fabs(mins.x), std::fabs(maxs.x)) :
				(std::max)(std::fabs(mins.y), std::fabs(maxs.y));
			if (engineerWall)
			{
				Vector worldMins(0, 0, 0), worldMaxs(0, 0, 0);
				c->WorldSpaceSurroundingBounds(&worldMins, &worldMaxs);
				int health = -1, wallTeam = -1;
				EmpiresPropCache::ReadEntityInt(prop, "m_iHealth", health);
				EmpiresPropCache::ReadEntityInt(prop, "m_iTeamNum", wallTeam);
				RCBOT_DIAG("[RCBOT2] vehicle obstacle wall health=%d team=%d solidflags=0x%x height=%.0f above_ground=%.0f measured=%.0f\n",
					health, wallTeam, c->GetSolidFlags(), worldMaxs.z - worldMins.z, worldMaxs.z - at.z,
					RCBotNavMesh::EngineerWallHeight(prop));
			}
		}
		t.active = true;
		t.userId = userId;
		t.prop = prop != nullptr ? engine->IndexOfEdict(prop) : -1;
		t.at = at;
		t.dir = dir;
		t.depth = depth;
		t.placedAt = now;
		t.lastSample = now;
		t.minDistance = 1.0e9f;
		t.stoppedNear = 0.0f;
		t.maneuverSeconds = 0.0f;
		t.reversesAtStart = v.stuckReverses;
		t.entry = forwardSpeed;
		RCBOT_DIAG("[RCBOT2] vehicle obstacle placed userid=%d chassis=%d prop=%d model=%s solid=%d at=(%.0f %.0f %.0f) "
			"route_yaw=%.0f ahead=%.0f lateral=%.0f depth=%.0f mins=(%.0f %.0f %.0f) maxs=(%.0f %.0f %.0f) "
			"veh=(%.0f %.0f %.0f) entry=%.0f maneuvers=%d tick=%d\n", userId, chassis, t.prop, t.model, solid,
			at.x, at.y, at.z, YawTo(Vector(0, 0, 0), dir), t.ahead, t.lateral, depth, mins.x, mins.y, mins.z,
			maxs.x, maxs.y, maxs.z, origin.x, origin.y, origin.z, forwardSpeed,
			rcbot_empires_vehicle_maneuvers.GetBool() ? 1 : 0, gpGlobals->tickcount);
		return;
	}
	if (!t.active || t.userId != userId)
		return;
	const float step = (std::min)(0.5f, (std::max)(0.0f, now - t.lastSample));
	t.lastSample = now;
	const float distance = Dist2D(origin, t.at);
	t.minDistance = (std::min)(t.minDistance, distance);
	if (distance < 600.0f && speed < 40.0f)
		t.stoppedNear += step;
	if (rcbot_empires_vehicle_maneuvers.GetBool() && v.maneuverValid && now >= v.reverseUntil)
		t.maneuverSeconds += step;
	const ICollideable* hull = vehicle->GetCollideable();
	const float halfLength = hull != nullptr ? (hull->OBBMaxs().y - hull->OBBMins().y) * 0.5f : 150.0f;
	Vector offset = origin - t.at;
	offset.z = 0.0f;
	const float along = DotProduct(offset, t.dir);
	const bool passed = along > t.depth + halfLength + 100.0f;
	const bool timeout = now - t.placedAt > 45.0f;
	if (passed || timeout)
	{
		RCBOT_DIAG("[RCBOT2] vehicle obstacle %s userid=%d t=%.2f min_dist=%.0f along=%.0f stopped_near=%.1f "
			"stuck_events=%d maneuver_s=%.1f entry=%.0f speed=%.0f pos=(%.0f %.0f %.0f) tick=%d\n",
			passed ? "passed" : "timeout", userId, now - t.placedAt, t.minDistance, along, t.stoppedNear,
			v.stuckReverses - t.reversesAtStart, t.maneuverSeconds, t.entry, speed, origin.x, origin.y, origin.z,
			gpGlobals->tickcount);
		t.active = false;
	}
}

// A human picks a side once and keeps it. The arc planner re-decided every
// 0.15 s and reached a centred barrier still undecided (obstacle runs 20261119-1405,
// -1418: seen 470-560 units ahead, stopped 1 s later). Pick the side with the
// smaller lateral offset that has a clear sweep beside and past the entity.
bool PlanVehicleDetour(edict_t* driver, edict_t* vehicle, const Vector& origin, const Vector& towards, int entityIndex,
	const int* passable, Vector& point, Vector& exitPoint, Vector& dir, float& offset, int& traces, int chassis)
{
	edict_t* entity = engine->PEntityOfEntIndex(entityIndex);
	if (entity == nullptr || entity->IsFree() || entity->GetCollideable() == nullptr)
		return false;
	dir = towards - origin;
	dir.z = 0.0f;
	if (dir.NormalizeInPlace() < 1.0f)
		return false;
	const Vector left(-dir.y, dir.x, 0.0f);
	Vector boxMins, boxMaxs;
	entity->GetCollideable()->WorldSpaceSurroundingBounds(&boxMins, &boxMaxs);
	float minA = 1.0e9f, maxA = -1.0e9f, minL = 1.0e9f, maxL = -1.0e9f;
	for (int corner = 0; corner < 4; ++corner)
	{
		const Vector c((corner & 1) ? boxMaxs.x : boxMins.x, (corner & 2) ? boxMaxs.y : boxMins.y, origin.z);
		const Vector d = c - origin;
		const float a = DotProduct(d, dir);
		const float l = DotProduct(d, left);
		minA = (std::min)(minA, a);
		maxA = (std::max)(maxA, a);
		minL = (std::min)(minL, l);
		maxL = (std::max)(maxL, l);
	}
	if (maxA < 0.0f || maxA - minA > 800.0f)
		return false;
	const ICollideable* hull = vehicle->GetCollideable();
	const Vector mins = hull->OBBMins();
	const Vector maxs = hull->OBBMaxs();
	const float halfWidth = (maxs.x - mins.x) * 0.5f;
	const float halfLength = (maxs.y - mins.y) * 0.5f;
	const float clearance = halfWidth + 48.0f;
	float groundZ = origin.z;
	{
		Ray_t ray;
		ray.Init(origin + Vector(0, 0, 80), origin - Vector(0, 0, 180));
		CTraceFilterWorldOnly world;
		trace_t hit;
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &world, &hit);
		++traces;
		if (hit.fraction < 1.0f)
			groundZ = hit.endpos.z;
	}
	const float bottom = (std::max)(mins.z, groundZ - origin.z + 30.0f);
	const float top = chassis >= 0 ?
		EmpiresVehicleClearance::HullSweepTopFromOrigin(chassis, groundZ - origin.z, maxs.z, bottom) :
		(std::max)(bottom + 1.0f, maxs.z);
	VehicleManeuverTraceFilter filter(driver, vehicle, origin, passable);
	auto sweepClear = [&](const Vector& a, const Vector& b)
	{
		Ray_t ray;
		ray.Init(a, b, Vector(-halfWidth, -halfWidth, bottom), Vector(halfWidth, halfWidth, top));
		trace_t hit;
		enginetrace->TraceRay(ray, MASK_SOLID, &filter, &hit);
		++traces;
		return !hit.startsolid && hit.fraction >= 1.0f;
	};
	const float options[2] = {maxL + clearance, minL - clearance};
	const int first = std::fabs(options[0]) <= std::fabs(options[1]) ? 0 : 1;
	for (int k = 0; k < 2; ++k)
	{
		const float lateralOffset = options[k == 0 ? first : 1 - first];
		if (std::fabs(lateralOffset) > 350.0f)
			continue;
		const Vector beside = origin + dir * ((minA + maxA) * 0.5f) + left * lateralOffset;
		const Vector behind = origin + dir * (maxA + halfLength + 80.0f) + left * lateralOffset;
		traces += 2;
		if (!GroundAt(beside, origin.z) || !GroundAt(behind, origin.z))
			continue;
		if (!sweepClear(origin, beside) || !sweepClear(beside, behind))
			continue;
		point = beside;
		exitPoint = behind;
		offset = lateralOffset;
		return true;
	}
	return false;
}

// The models face local +Y. Each step sweeps one world-axis box from the
// middle of the body at the old pose to the leading bumper at the next pose.
// A box of half size w / (|cos| + |sin|) spans exactly the body half width w
// across the motion at any heading, so diagonal passages are not narrowed.
// Starting at the body middle keeps a contact at the other end (nose on an
// obstacle while reversing) from making every arc start solid.
//
// Arc 0 follows the route controller: it pursues the lookahead point (its
// line is clear of world geometry by construction) and counts as clear once it
// gets there. A fixed-lock arc ran into the walls of the next road bend
// 1000+ units ahead and caused swerves at full speed (VF runs 20261119-1336..1339).
VehicleManeuver ChooseVehicleManeuver(edict_t* driver, edict_t* vehicle, int chassis, const Vector& origin,
	float heading, float speed, float forwardSpeed, const Vector& goal, const Vector& goalNext, const Vector& routeFrom,
	float routeSteer, float previousSpeed, float previousSteer, bool recover, const int* passable, int& traces)
{
	const ICollideable* hull = vehicle->GetCollideable();
	const Vector mins = hull->OBBMins();
	const Vector maxs = hull->OBBMaxs();
	const float halfWidth = (maxs.x - mins.x) * 0.5f;
	const float halfLength = (maxs.y - mins.y) * 0.5f;
	const float lateral = (mins.x + maxs.x) * 0.5f;
	const float middleY = (mins.y + maxs.y) * 0.5f;
	constexpr float kGroundClearance = 30.0f; // body box starts this far above the ground under the vehicle
	constexpr float decel = 330.0f; // measured straight braking averages 400-450 HU/s²
	constexpr float latency = 0.25f;
	const float step = speed > 450.0f ? 120.0f : 80.0f;
	// Yaw follows a new side input only after ~0.25-0.35 s (turn-test samples).
	const float steerLag = (std::max)(40.0f, speed * 0.3f);
	const float distanceToGoal = Dist2D(origin, goal);
	const float brakeDistance = speed * speed / (2 * decel) + speed * latency;
	// Look further than the stopping distance: an evasive arc needs room to
	// move the body sideways (NF runs saw the barrier only ~230 units ahead).
	const float horizon = (std::min)(1400.0f, (std::max)(500.0f, (std::max)(brakeDistance + step, speed * 1.3f)));
	const float radius = TurnRadius(chassis, speed);
	const float desiredTurn = NormalizeYaw(YawTo(origin, goal) - heading);
	Vector track = goal - routeFrom;
	track.z = 0.0f;
	const float trackLength = track.Length2D();
	if (trackLength > 1.0f)
		track /= trackLength;
	auto offTrack = [&](const Vector& p)
	{
		if (trackLength <= 1.0f)
			return 0.0f;
		Vector d = p - routeFrom;
		d.z = 0.0f;
		const float t = (std::max)(0.0f, (std::min)(trackLength, DotProduct(d, track)));
		return (d - track * t).Length2D();
	};
	VehicleManeuverTraceFilter filter(driver, vehicle, origin, passable);
	CTraceFilterWorldOnly ground;
	auto groundHeight = [&](const Vector& point, float& height)
	{
		Ray_t ray;
		ray.Init(point + Vector(0, 0, 80), point - Vector(0, 0, 180));
		trace_t hit;
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &ground, &hit);
		++traces;
		height = hit.endpos.z;
		return hit.fraction < 1.0f && !hit.startsolid;
	};

	VehicleManeuver best;
	float groundZ = 0.0f;
	if ((!recover && forwardSpeed < -80.0f) || !groundHeight(origin, groundZ))
		return best;
	// Box bottom relative to the pose: the hull box reaches below the wheel
	// contact (NF Light mins.z -45 with the origin ~28 above ground).
	const float boxBottom = (std::max)(mins.z, groundZ - origin.z + kGroundClearance);
	const float boxTop = EmpiresVehicleClearance::HullSweepTopFromOrigin(chassis, groundZ - origin.z, maxs.z, boxBottom);
	float bestScore = 0.0f;
	float routeClear = -1.0f;
	float escapeSteer = routeSteer;
	float escapeClear = -1.0f;
	for (const float direction : {1.0f, -1.0f})
	{
		if ((direction < 0.0f && (forwardSpeed > 80.0f || speed > 220.0f)) ||
			(direction > 0.0f && forwardSpeed < -80.0f))
			continue;
		const float limit = direction > 0.0f ? horizon : 240.0f;
		const float lead = direction > 0.0f ? maxs.y : mins.y;
		const float steering[] = {direction * routeSteer, 0.0f, -0.5f, 0.5f, -1.0f, 1.0f};
		for (std::size_t i = 0; i < sizeof(steering) / sizeof(steering[0]); ++i)
		{
			const bool pursuit = i == 0 && direction > 0.0f;
			const float steer = steering[i];
			if (i > 0 && std::fabs(steer - steering[0]) < 0.1f)
				continue;
			Vector position = origin;
			float yaw = heading;
			float floor = groundZ;
			float clear = 0.0f;
			float nearest = distanceToGoal;
			float lastSteer = previousSteer;
			bool reachedGoal = false;
			bool pastGoal = false; // pursuit: on to the route point after the lookahead point
			for (float distance = step; distance <= limit; distance += step)
			{
				float command = steer;
				if (pursuit)
				{
					// Same law as the route controller: full lock at 30 degrees error.
					const float err = NormalizeYaw(YawTo(position, pastGoal ? goalNext : goal) - yaw);
					command = (std::max)(-1.0f, (std::min)(1.0f, -err / 30.0f));
				}
				// The wheels reach a new lock over steerLag (forward only; a
				// reversing arc starts from a stop with the wheels already set).
				const float blend = direction > 0.0f ?
					(std::min)(1.0f, step / steerLag) : 1.0f;
				const float applied = lastSteer + (command - lastSteer) * blend;
				lastSteer = applied;
				const float turn = -direction * applied * step / radius * (180.0f / kPi);
				const float nextYaw = yaw + turn;
				const Vector axis = YawDir(nextYaw);
				const Vector side = YawDir(nextYaw - 90.0f);
				Vector next = position + YawDir(yaw + turn * 0.5f) * (direction * step);
				float nextFloor = 0.0f;
				if (!groundHeight(next, nextFloor) || std::fabs(nextFloor - floor) > 48.0f ||
					PushAgainst(next, nextYaw + (direction < 0.0f ? 180.0f : 0.0f)))
					break;
				next.z += nextFloor - floor;
				const Vector oldAxis = YawDir(yaw);
				const Vector oldSide = YawDir(yaw - 90.0f);
				const Vector middle = YawDir(yaw + turn * 0.5f);
				const float spread = std::fabs(middle.x) + std::fabs(middle.y); // 1 .. 1.414
				const float padding = halfLength * std::fabs(turn) * kPi / 360.0f + 2.0f;
				const float extent = halfWidth / spread + padding;
				const Vector from = position + oldAxis * middleY + oldSide * lateral;
				const Vector to = next + axis * lead + side * lateral;
				Ray_t ray;
				ray.Init(from, to, Vector(-extent, -extent, boxBottom), Vector(extent, extent, boxTop));
				trace_t hit;
				enginetrace->TraceRay(ray, MASK_SOLID, &filter, &hit);
				++traces;
				// A drivable slope (normal up to ~45 degrees) is ground, not an
				// obstacle: the ground probes above judge steps and drops.
				const bool slope = !hit.startsolid && hit.fraction < 1.0f && hit.plane.normal.z >= 0.7f;
				edict_t* obstacle = hit.m_pEnt != nullptr ? servergameents->BaseEntityToEdict(hit.m_pEnt) : nullptr;
				const int obstacleIndex = obstacle != nullptr ? engine->IndexOfEdict(obstacle) : 0;
				bool kerb = false;
				if (!slope && !hit.startsolid && hit.fraction < 1.0f && obstacleIndex == 0)
				{
					// A world face lower than the ground probes' 48-unit step
					// (kerb, ledge) is climbed, not a wall: sweep again with the
					// box bottom above it. BE VF run 20261119-135959 braked to a
					// stop at such a line the regular driver crosses.
					const float stepBottom = groundZ - origin.z + 50.0f;
					if (stepBottom < boxTop - 1.0f)
					{
						Ray_t high;
						high.Init(from, to, Vector(-extent, -extent, stepBottom), Vector(extent, extent, boxTop));
						trace_t above;
						enginetrace->TraceRay(high, MASK_SOLID, &filter, &above);
						++traces;
						kerb = !above.startsolid && above.fraction >= 1.0f;
					}
				}
				if ((hit.fraction < 1.0f || hit.startsolid) && !slope && !kerb)
				{
					// Overlapping an entity while rolling on means it does not
					// stop vehicles (VF runs: emp_eng_map_brush at 418 HU/s,
					// emp_resource_point at 483 HU/s). Ignore it for a while.
					if (pursuit && hit.startsolid && distance == step && obstacleIndex > 0 && forwardSpeed > 150.0f)
						best.passableCandidate = obstacleIndex;
					if (pursuit)
					{
						best.blocker = obstacleIndex;
						best.blockDistance = distance - step + step * hit.fraction;
						best.blockNormalZ = hit.startsolid ? -2.0f : hit.plane.normal.z;
						best.blockAt = hit.endpos;
						const ICollideable* blockCollide = obstacle != nullptr ? obstacle->GetCollideable() : nullptr;
						best.blockerGroup = blockCollide != nullptr ? blockCollide->GetCollisionGroup() : -1;
						best.blockerSolid = blockCollide != nullptr ? static_cast<int>(blockCollide->GetSolid()) : -1;
						best.blockContents = hit.contents;
						snprintf(best.blockSurface, sizeof(best.blockSurface), "%s",
							hit.surface.name != nullptr ? hit.surface.name : "-");
					}
					break;
				}
				traces += 2;
				if (!GroundAt(next + side * halfWidth, next.z) || !GroundAt(next - side * halfWidth, next.z))
					break;
				clear = distance;
				position = next;
				yaw = nextYaw;
				floor = nextFloor;
				nearest = (std::min)(nearest, Dist2D(position, goal));
				// Follow the route past the lookahead point to its next corner, so an
				// obstacle just behind the lookahead point is seen in time (NF run
				// 20261119-135143 saw the barrier late). Stop at that corner.
				if (pursuit && !pastGoal && Dist2D(position, goal) < step)
					pastGoal = true;
				if (pursuit && pastGoal && Dist2D(position, goalNext) < step)
				{
					reachedGoal = true;
					break;
				}
			}
			const bool horizonClear = reachedGoal || clear + step > limit;
			if (pursuit)
			{
				routeClear = clear;
				// Ground checks and world geometry are handled by regular driving.
				// Take over only for an entity hit on the regular arc or during
				// recovery from a maneuver stall.
				if (!recover && (best.blocker <= 0 || best.passableCandidate > 0))
					return best;
			}
			if (direction > 0.0f && clear > escapeClear + 1.0f)
			{
				escapeClear = clear;
				escapeSteer = pursuit ? routeSteer : steer;
			}
			if (clear < 2 * step)
				continue;
			const float remaining = Dist2D(position, goal);
			const float alignment = std::fabs(NormalizeYaw(
				(remaining > nearest + step ? YawTo(origin, goal) : YawTo(position, goal)) - yaw));
			const float alignmentGain = std::fabs(desiredTurn) - alignment;
			const float progress = distanceToGoal - (direction > 0.0f ? nearest : remaining);
			const float switchCost = previousSpeed * direction < 0.0f ? 45.0f : 0.0f;
			// Prefer arcs that rejoin the route line instead of chasing the
			// lookahead point across open ground, and arcs that stay open: a
			// blocked arc's progress up to the obstacle only leads to a stop
			// (BE run 20261119-1333: kept straight, braked, hit the barrier).
			float score = progress + 2.0f * alignmentGain - switchCost - 16.0f * std::fabs(steer - previousSteer) -
				0.5f * offTrack(position) - (horizonClear ? 0.0f : 1.5f * (limit - clear));
			if (direction < 0.0f)
				score = recover ? 500.0f + clear - switchCost - 16.0f * std::fabs(steer - previousSteer) :
					2.5f * alignmentGain + 0.3f * progress - 65.0f - switchCost;
			const float brakeRoom = clear - step;
			const float reaction = decel * latency;
			const float safeSpeed = horizonClear ? 800.0f :
				std::sqrt(reaction * reaction + 2 * decel * (std::max)(0.0f, brakeRoom)) - reaction;
			if (score > bestScore)
			{
				bestScore = score;
				best.valid = true;
				best.steer = steer;
				// The turn model already ties the arc to the speed; keep only a
				// mild cap for stability at full lock.
				const float turnSpeed = 800.0f - 200.0f * std::fabs(steer);
				best.speed = direction * (std::min)(safeSpeed, direction > 0.0f ? turnSpeed : 180.0f);
			}
		}
	}
	// No usable arc but the route path is blocked: brake to what the free
	// distance allows and steer toward the most open side. Handing back to
	// the route controller here meant full throttle into the obstacle (NF runs
	// 20261119-1330/-1334 sat up on the barrier and gave up).
	if (!best.valid && routeClear >= 0.0f && best.blocker >= 0 && best.passableCandidate < 0)
	{
		const float reaction = decel * latency;
		const float room = (std::max)(0.0f, routeClear - step);
		best.valid = true;
		best.braking = true;
		best.steer = escapeSteer;
		best.speed = (std::max)(0.0f, std::sqrt(reaction * reaction + 2 * decel * room) - reaction);
		// A wheeled vehicle cannot turn standing. With room left before the
		// obstacle, creep on the open lock instead of stopping short (BE VF run
		// 20261119-144123: stopped 143 units before a wall gap and stalled).
		if (best.blockDistance > 100.0f)
			best.speed = (std::max)(best.speed, 120.0f);
	}
	return best;
}

// Vehicle factory bay: the exit ramp is local +X (NF bounds -414..920, BE
// -748..1200, reverse-engineering/notes/vehicle-driving.md section 9).
void FactoryPoints(edict_t* factory, Vector& entrance, Vector& inside)
{
	const Vector origin = CBotGlobals::entityOrigin(factory);
	float yaw = 0.0f;
	if (factory->GetCollideable() != nullptr)
		yaw = factory->GetCollideable()->GetCollisionAngles().y;
	const bool be = factory->GetClassName() != nullptr && std::strstr(factory->GetClassName(), "imp") != nullptr;
	const Vector dir = YawDir(yaw);
	entrance = origin + dir * (be ? 1450.0f : 1170.0f);
	inside = origin + dir * (be ? 350.0f : 300.0f);
}

// Vehicle factory spawn pad (attachment "build", vehicle-driving.md section 9).
Vector FactoryBuildSpot(edict_t* factory)
{
	const Vector origin = CBotGlobals::entityOrigin(factory);
	float yaw = 0.0f;
	if (factory->GetCollideable() != nullptr)
		yaw = factory->GetCollideable()->GetCollisionAngles().y;
	const bool be = factory->GetClassName() != nullptr && std::strstr(factory->GetClassName(), "imp") != nullptr;
	if (be)
		return origin + Vector(0.0f, 0.0f, 200.0f);
	return origin + YawDir(yaw) * 172.5f + Vector(0.0f, 0.0f, 172.5f);
}

bool IsNearFactoryBay(edict_t* factory, const Vector& pos, const float radius)
{
	if (factory == nullptr || factory->IsFree())
		return false;
	Vector entrance, inside;
	FactoryPoints(factory, entrance, inside);
	const Vector a = FactoryBuildSpot(factory);
	const Vector ab(entrance.x - a.x, entrance.y - a.y, 0.0f);
	const float lenSq = ab.x * ab.x + ab.y * ab.y;
	float t = 0.0f;
	if (lenSq > 1.0f)
		t = (std::max)(0.0f, (std::min)(1.0f, ((pos.x - a.x) * ab.x + (pos.y - a.y) * ab.y) / lenSq));
	const Vector closest(a.x + ab.x * t, a.y + ab.y * t, a.z);
	return Dist2D(pos, closest) < radius;
}

bool InFactoryBounds(edict_t* factory, const Vector& point, float pad)
{
	ICollideable* collision = factory != nullptr && !factory->IsFree() ? factory->GetCollideable() : nullptr;
	if (collision == nullptr)
		return false;
	Vector local;
	VectorITransform(point, collision->CollisionToWorldTransform(), local);
	const Vector& mins = collision->OBBMins();
	const Vector& maxs = collision->OBBMaxs();
	return local.x >= mins.x - pad && local.x <= maxs.x + pad &&
		local.y >= mins.y - pad && local.y <= maxs.y + pad;
}

bool HasNearbyHumanPlayer(const int team, const Vector& pos, const float radius)
{
	for (int p = 1; p <= gpGlobals->maxClients; ++p)
	{
		edict_t* player = engine->PEntityOfEntIndex(p);
		if (player == nullptr || player->IsFree() || !CBotGlobals::entityIsAlive(player))
			continue;
		if (CClassInterface::getTeam(player) != team)
			continue;
		if (CBots::getBotPointer(player) != nullptr || Dist2D(CBotGlobals::entityOrigin(player), pos) >= radius)
			continue;
		IPlayerInfo* info = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(player) : nullptr;
		if (info == nullptr || !info->IsFakeClient())
			return true;
	}
	return false;
}

// Per-vehicle empty duration and bot-abandon history (3.26 3b / 3.17).
struct VehicleEmptyTrack
{
	float emptySince = -1.0f;
	Vector emptyAt = Vector(0.0f, 0.0f, 0.0f);
	int serial = -1;
};


VehicleEmptyTrack g_vehicleEmpty[MAX_EDICTS];
BotAbandonRecord g_botAbandon[MAX_EDICTS];
EmpiresVehicleQuarantine::QuarantinedVehicleRegistry g_vehicleQuarantine;

float UpdateVehicleEmptyTime(edict_t* e, const int idx, const int driver, const float now)
{
	if (e == nullptr || idx < 0 || idx >= MAX_EDICTS)
		return 0.0f;
	VehicleEmptyTrack& tr = g_vehicleEmpty[idx];
	const int serial = e->m_NetworkSerialNumber;
	const Vector at = CBotGlobals::entityOrigin(e);
	if (driver >= 0)
	{
		tr.emptySince = -1.0f;
		return 0.0f;
	}
	if (tr.serial != serial || (tr.emptyAt - at).Length() > 100.0f ||
		tr.emptySince > now || tr.emptySince < 0.0f)
	{
		tr.serial = serial;
		tr.emptySince = now;
		tr.emptyAt = at;
	}
	return now - tr.emptySince;
}

void RecordBotVehicleAbandon(edict_t* e, const int idx, const int userId, const Vector& pos, const float now,
	const float halfWidth, const bool inOwnFactoryBay)
{
	if (e == nullptr || idx < 0 || idx >= MAX_EDICTS)
		return;
	BotAbandonRecord& rec = g_botAbandon[idx];
	const int serial = e->m_NetworkSerialNumber;
	if (rec.serial == serial)
		++rec.abandonCount;
	else
		rec.abandonCount = 1;
	rec.serial = serial;
	rec.lastDriverUserId = userId;
	rec.abandonedAt = now;
	rec.abandonedPos = pos;
	const int vehTeam = CClassInterface::getTeam(e);
	g_vehicleQuarantine.RecordGiveUp(idx, serial, vehTeam, userId, pos.x, pos.y, pos.z,
		halfWidth > 1.0f ? halfWidth : 100.0f, inOwnFactoryBay, now);
}

void ClearBotVehicleAbandonIfMoved(edict_t* e, const int idx, const Vector& pos)
{
	if (e == nullptr || idx < 0 || idx >= MAX_EDICTS)
		return;
	const int serial = e->m_NetworkSerialNumber;
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	g_vehicleQuarantine.ObserveLiveVehicle(idx, serial, EmpiresVehicleAlive(nullptr, e), pos.x, pos.y, now);
	BotAbandonRecord& rec = g_botAbandon[idx];
	if (rec.serial == serial && rec.abandonCount > 0 &&
		Dist2D(pos, rec.abandonedPos) > EmpiresVehicleQuarantine::kQuarantineInvalidateMoveDist)
	{
		rec.abandonCount = 0;
		rec.abandonedAt = 0.0f;
	}
}

bool IsVehicleQuarantinedForAdoption(edict_t* e, const int idx, const int candidateUserId,
	const bool clearingOwnFactoryBay, const float now)
{
	if (e == nullptr || e->IsFree() || idx < 0 || idx >= MAX_EDICTS)
		return false;
	const int serial = e->m_NetworkSerialNumber;
	const Vector pos = CBotGlobals::entityOrigin(e);
	g_vehicleQuarantine.ObserveLiveVehicle(idx, serial, EmpiresVehicleAlive(nullptr, e), pos.x, pos.y, now);
	return g_vehicleQuarantine.IsQuarantinedForAdoption(idx, serial, candidateUserId, clearingOwnFactoryBay, now);
}

// Way around the factory to its ramp: the mesh still has areas under a
// factory built after generation, so a plain route ran into its back wall
// (run 205248). Wave 3 (Task 4): plan around BOTH sides of the VF and verify
// real navmesh reachability leg-by-leg to the ramp entrance, choosing the
// shortest genuinely reachable route.
std::vector<Vector> FactoryRoute(edict_t* factory, const Vector& from)
{
	const Vector origin = CBotGlobals::entityOrigin(factory);
	float yaw = 0.0f;
	if (factory->GetCollideable() != nullptr)
		yaw = factory->GetCollideable()->GetCollisionAngles().y;
	const bool be = factory->GetClassName() != nullptr && std::strstr(factory->GetClassName(), "imp") != nullptr;
	const Vector fwd = YawDir(yaw);
	const Vector left(-fwd.y, fwd.x, 0.0f);
	const float localX = DotProduct(from - origin, fwd);
	const float localY = DotProduct(from - origin, left);
	const float preferredSide = localY >= 0.0f ? 1.0f : -1.0f;
	const float sideOut = be ? 900.0f : 1050.0f;
	const float backOut = be ? -950.0f : -600.0f;
	const float frontOut = be ? 1400.0f : 1150.0f;

	Vector entrance, inside;
	FactoryPoints(factory, entrance, inside);

	auto snapPoints = [&](std::vector<Vector>& pts) {
		// The points lie around the factory, so they take its height, not the buyer's.
		for (Vector& point : pts)
		{
			point.z = origin.z;
			Vector mesh;
			if (RCBotNavMesh::IsLoaded() && RCBotNavMesh::ClosestPointOnMesh(point, 200.0f, mesh))
				point = mesh;
		}
	};

	auto buildSideCandidate = [&](float side) {
		std::vector<Vector> pts;
		if (localX < frontOut - 100.0f || std::fabs(localY) < sideOut - 100.0f)
		{
			if (localX < 0.0f)
				pts.push_back(origin + fwd * backOut + left * (side * sideOut));
			pts.push_back(origin + fwd * frontOut + left * (side * sideOut));
		}
		pts.push_back(entrance);
		snapPoints(pts);
		return pts;
	};

	std::vector<std::vector<Vector>> candidates;
	// Already in front of the ramp: consider direct entrance first.
	if (localX >= frontOut - 100.0f && std::fabs(localY) <= sideOut)
	{
		std::vector<Vector> direct = {entrance};
		snapPoints(direct);
		candidates.push_back(direct);
	}
	candidates.push_back(buildSideCandidate(preferredSide));
	candidates.push_back(buildSideCandidate(-preferredSide));

	if (!RCBotNavMesh::IsLoaded())
		return candidates.front();

	auto evaluateRoute = [&](const std::vector<Vector>& pts, bool& allReachable, int& reachedLegs, float& totalLen) {
		allReachable = !pts.empty();
		reachedLegs = 0;
		totalLen = 0.0f;
		Vector cur = from;
		for (const Vector& pt : pts)
		{
			RCBotNavMesh::Path path;
			const RCBotNavMesh::PathResult res = RCBotNavMesh::BuildPath(cur, pt, path);
			const bool legOk = res == RCBotNavMesh::PathResult::SUCCESS && !path.partial &&
				!path.points.empty() && Dist2D(path.points.back(), pt) < 220.0f;
			if (legOk)
			{
				++reachedLegs;
				totalLen += path.length;
			}
			else
			{
				allReachable = false;
				totalLen += Dist2D(cur, pt) * 4.0f + 5000.0f;
			}
			cur = pt;
		}
	};

	int bestIdx = 0;
	bool bestAll = false;
	int bestLegs = -1;
	float bestLen = 1.0e12f;
	for (int i = 0; i < static_cast<int>(candidates.size()); ++i)
	{
		bool all = false;
		int legs = 0;
		float len = 0.0f;
		evaluateRoute(candidates[i], all, legs, len);
		const bool better = (all && !bestAll) ||
			(all == bestAll && (all ? (len < bestLen) : (legs > bestLegs || (legs == bestLegs && len < bestLen))));
		if (better)
		{
			bestIdx = i;
			bestAll = all;
			bestLegs = legs;
			bestLen = len;
		}
	}
	if (!bestAll)
	{
		// Neither full corner route was completely reachable (e.g. cliff/plateau edge):
		// test direct navmesh path to the ramp entrance before falling back.
		std::vector<Vector> direct = {entrance};
		snapPoints(direct);
		bool directAll = false;
		int directLegs = 0;
		float directLen = 0.0f;
		evaluateRoute(direct, directAll, directLegs, directLen);
		if (directAll)
			return direct;
	}
	return candidates[bestIdx];
}

// The game's CTraceFilterNoNPCsOrPlayer is a CTraceFilterSimple with
// COLLISION_GROUP_NONE: CGameRules::ShouldCollide (0x3fd760) rejects groups
// 10 (in vehicle), 12 (vehicle clip) and 15 against NONE. The bay's
// emp_building_vehicle_physbox is group 12 (CEmpBuildingVehiclePhysbox::Spawn
// 0x61971b), so the game's trace passes through it (run 113715: bought in the
// bay although the plain trace hit the physbox).
class CTraceFilterGameNone : public CTraceFilterNoPlayers
{
public:
	bool ShouldHitEntity(IHandleEntity* handle, int mask) override
	{
		if (!CTraceFilterNoPlayers::ShouldHitEntity(handle, mask))
			return false;
		IServerUnknown* unknown = static_cast<IServerUnknown*>(handle);
		ICollideable* collide = unknown != nullptr ? unknown->GetCollideable() : nullptr;
		if (collide == nullptr)
			return true;
		const int group = collide->GetCollisionGroup();
		return group != 10 && group != 12 && group != 15;
	}
};

// TODO 62: RepairPadEntrances measures static map/building clearance ONLY; ignore emp_vehicle so
// a friendly tank currently repairing on the pad never causes 0 open entrances -> 60 s padSkip.
class CTraceFilterPadGeometry : public CTraceFilterGameNone
{
public:
	bool ShouldHitEntity(IHandleEntity* handle, int mask) override
	{
		if (!CTraceFilterGameNone::ShouldHitEntity(handle, mask))
			return false;
		IServerUnknown* unknown = static_cast<IServerUnknown*>(handle);
		IServerNetworkable* networkable = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
		edict_t* e = networkable != nullptr ? networkable->GetEdict() : nullptr;
		if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
			std::strcmp(e->GetClassName(), "emp_vehicle") == 0)
		{
			return false;
		}
		return true;
	}
};

// Repair pads are drive-through with two open ends (user). Trace a
// vehicle-wide hull from outside each side of the station's box toward its
// centre; sides that get through are entrances. Returns the open entry
// points (300 outside the box) and logs every side.
std::vector<Vector> RepairPadEntrances(edict_t* station, float z, char* why, size_t whySize,
	Vector* outBayCenter)
{
	std::vector<Vector> open;
	ICollideable* c = station->GetCollideable();
	if (c == nullptr || enginetrace == nullptr)
		return open;
	const Vector centre = CBotGlobals::entityOrigin(station);
	if (outBayCenter != nullptr)
		*outBayCenter = centre;
	const float yaw = c->GetCollisionAngles().y;
	const Vector mins = c->OBBMins(), maxs = c->OBBMaxs();
	const float extent[4] = {maxs.x, maxs.y, -mins.x, -mins.y};
	bool sideOpen[4] = {false, false, false, false};
	int firstOpenK = -1;
	size_t used = 0;
	if (why != nullptr && whySize > 0)
		why[0] = '\0';
	for (int k = 0; k < 4; ++k)
	{
		const Vector dir = YawDir(yaw + 90.0f * k);
		Vector start = centre + dir * (extent[k] + 220.0f);
		Vector end = centre + dir * 100.0f;
		// Wave 3 (Task 3): Always trace at the repair station's own height rather than the
		// retreating vehicle's distant origin Z (hill/valley offsets misclassified closed sides).
		start.z = end.z = centre.z + 44.0f;
		Ray_t ray;
		ray.Init(start, end, Vector(-72, -72, 0), Vector(72, 72, 68));
		CTraceFilterPadGeometry filter;
		trace_t hit;
		enginetrace->TraceRay(ray, MASK_SOLID, &filter, &hit);
		const float reached = Dist2D(hit.endpos, centre);
		const bool isOpen = !hit.startsolid && reached < extent[k] * 0.5f;
		sideOpen[k] = isOpen;
		if (isOpen && firstOpenK < 0)
			firstOpenK = k;
		if (why != nullptr && used < whySize)
		{
			const char* cls = "none";
			if (hit.m_pEnt != nullptr && hit.fraction < 1.0f)
			{
				IServerNetworkable* n = reinterpret_cast<IServerUnknown*>(hit.m_pEnt)->GetNetworkable();
				edict_t* he = n != nullptr ? n->GetEdict() : nullptr;
				cls = he != nullptr && he->GetClassName() != nullptr ? he->GetClassName() : "?";
			}
			const int n = snprintf(why + used, whySize - used, "side%d yaw=%.0f ext=%.0f reach=%.0f ss=%d hit=%s %s; ",
				k, NormalizeYaw(yaw + 90.0f * k), extent[k], reached, hit.startsolid ? 1 : 0, cls,
				isOpen ? "OPEN" : "closed");
			if (n > 0)
				used += static_cast<size_t>(n);
		}
	}
	Vector bayCenter = centre;
	if (firstOpenK >= 0)
	{
		const Vector axisDir = YawDir(yaw + 90.0f * firstOpenK);
		const Vector axisPerp(-axisDir.y, axisDir.x, 0.0f);
		static constexpr float kLats[9] = {-96.0f, -72.0f, -48.0f, -24.0f, 0.0f, 24.0f, 48.0f, 72.0f, 96.0f};
		float hullFracs[9] = {};
		float roofFracs[9] = {};
		int openSides = 0;
		for (int k = 0; k < 4; ++k)
		{
			if (!sideOpen[k])
				continue;
			++openSides;
			const Vector sDir = YawDir(yaw + 90.0f * k);
			CTraceFilterPadGeometry filter;
			for (int li = 0; li < 9; ++li)
			{
				const Vector laneBase = centre + axisPerp * kLats[li];
				Vector hStart = laneBase + sDir * (extent[k] + 180.0f);
				Vector hEnd = laneBase - sDir * 60.0f;
				hStart.z = hEnd.z = centre.z + 48.0f;
				Ray_t hRay;
				hRay.Init(hStart, hEnd, Vector(-88, -88, 0), Vector(88, 88, 92));
				trace_t hHit;
				enginetrace->TraceRay(hRay, MASK_SOLID, &filter, &hHit);
				hullFracs[li] += hHit.startsolid ? 0.0f : hHit.fraction;

				Vector rStart = hStart;
				Vector rEnd = hEnd;
				rStart.z = rEnd.z = centre.z + 140.0f;
				Ray_t rRay;
				rRay.Init(rStart, rEnd, Vector(-88, -88, 0), Vector(88, 88, 80));
				trace_t rHit;
				enginetrace->TraceRay(rRay, MASK_SOLID, &filter, &rHit);
				roofFracs[li] += rHit.startsolid ? 0.0f : rHit.fraction;
			}
		}
		if (openSides > 0)
		{
			const float inv = 1.0f / static_cast<float>(openSides);
			for (int li = 0; li < 9; ++li)
			{
				hullFracs[li] *= inv;
				roofFracs[li] *= inv;
			}
			const float bayLat = EmpiresVehicleHighway::SelectBestPadBayLateralOffset(
				kLats, hullFracs, roofFracs, 9);
			bayCenter = centre + axisPerp * bayLat;
			bayCenter.z = centre.z;
		}
	}
	if (outBayCenter != nullptr)
		*outBayCenter = bayCenter;
	for (int k = 0; k < 4; ++k)
	{
		if (!sideOpen[k])
			continue;
		const Vector dir = YawDir(yaw + 90.0f * k);
		Vector entry = bayCenter + dir * (extent[k] + 340.0f);
		entry.z = centre.z;
		Vector onMesh;
		if (RCBotNavMesh::IsLoaded() && RCBotNavMesh::ClosestPointOnMesh(entry, 160.0f, onMesh))
		{
			const Vector rel = onMesh - bayCenter;
			const float lateral = std::fabs(-rel.x * dir.y + rel.y * dir.x);
			if (lateral < 90.0f)
				entry = onMesh;
		}
		open.push_back(entry);
	}
	return open;
}

// CEmpPlayer::IsInFactory (0x65fe80): player hull traced 1024 up (GameFactoryRoofHit) and 1024 down with
// CTraceFilterNoNPCsOrPlayer and MASK_SOLID must hit the factory first, and
// the factory must be the player's handle +0x1454 (set by Touch or by
// emp_vehicle_factory <index>, Command_emp_vehicle_factory 0x64d090).
edict_t* GameFactoryTraceHit(const Vector& at, bool* startSolid, float* fraction)
{
	if (enginetrace == nullptr)
		return nullptr;
	Ray_t ray;
	ray.Init(at, at - Vector(0, 0, 1024), Vector(-16, -16, 0), Vector(16, 16, 72));
	CTraceFilterGameNone filter;
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_SOLID, &filter, &hit);
	if (startSolid != nullptr)
		*startSolid = hit.startsolid;
	if (fraction != nullptr)
		*fraction = hit.fraction;
	if (hit.m_pEnt == nullptr)
		return nullptr;
	IServerNetworkable* networkable = reinterpret_cast<IServerUnknown*>(hit.m_pEnt)->GetNetworkable();
	return networkable != nullptr ? networkable->GetEdict() : nullptr;
}

// IsInFactory traces the hull UP first (origin + 1024, TraceRay 0x6601d2, gdb 2026-11-14):
// the buyer must stand under the factory roof; on the ramp or apron the purchase fails silently
// (run 103144: 20 purchases, no vehicle).
edict_t* GameFactoryRoofHit(const Vector& at)
{
	if (enginetrace == nullptr)
		return nullptr;
	Ray_t ray;
	ray.Init(at, at + Vector(0, 0, 1024), Vector(-16, -16, 0), Vector(16, 16, 72));
	CTraceFilterGameNone filter;
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_SOLID, &filter, &hit);
	if (hit.m_pEnt == nullptr)
		return nullptr;
	IServerNetworkable* networkable = reinterpret_cast<IServerUnknown*>(hit.m_pEnt)->GetNetworkable();
	return networkable != nullptr ? networkable->GetEdict() : nullptr;
}

bool StandingInFactory(edict_t* player, edict_t* factory)
{
	if (player == nullptr || factory == nullptr)
		return false;
	const Vector at = CBotGlobals::entityOrigin(player);
	return GameFactoryTraceHit(at) == factory && GameFactoryRoofHit(at) == factory;
}

// Fallback when the bot is not in the factory at the bay centre: spots where
// IsInFactory holds. Each column's factory surfaces (line ray against the
// factory only, restarted below each hit) are tested with the game condition:
// player hull free, and the hull traced down from there hits the factory.
bool FindFactoryStandSpot(edict_t* factory, const Vector& near, Vector& spot, int& candidates,
	char* why, size_t whySize)
{
	candidates = 0;
	int surfaces = 0, blocked = 0, notFactory = 0;
	if (factory->GetCollideable() == nullptr || enginetrace == nullptr)
		return false;
	Vector mins, maxs;
	factory->GetCollideable()->WorldSpaceSurroundingBounds(&mins, &maxs);
	const float floorTop = CBotGlobals::entityOrigin(factory).z + 200.0f; // skip roofs
	float best = 1.0e9f;
	for (float x = mins.x + 16.0f; x <= maxs.x - 16.0f; x += 32.0f)
		for (float y = mins.y + 16.0f; y <= maxs.y - 16.0f; y += 32.0f)
		{
			Vector start(x, y, maxs.z + 8.0f);
			const Vector end(x, y, mins.z - 64.0f);
			for (int it = 0; it < 10 && start.z > end.z; ++it)
			{
				Ray_t ray;
				ray.Init(start, end);
				trace_t hit;
				enginetrace->ClipRayToEntity(ray, MASK_SOLID, factory->GetUnknown(), &hit);
				if (hit.startsolid)
				{
					start.z = (std::min)(start.z + (end.z - start.z) * hit.fractionleftsolid, start.z) - 2.0f;
					continue;
				}
				if (hit.fraction >= 1.0f)
					break;
				const Vector surface = hit.endpos;
				start.z = surface.z - 2.0f;
				if (surface.z > floorTop)
					continue;
				++surfaces;
				const Vector p = surface + Vector(0, 0, 2);
				Ray_t box;
				box.Init(p, p, Vector(-16, -16, 0), Vector(16, 16, 72));
				CTraceFilterGameNone filter;
				trace_t occupied;
				enginetrace->TraceRay(box, MASK_PLAYERSOLID, &filter, &occupied);
				if (occupied.startsolid || occupied.allsolid)
				{
					++blocked;
					continue;
				}
				if (GameFactoryTraceHit(p) != factory || GameFactoryRoofHit(p) != factory)
				{
					++notFactory;
					continue;
				}
				++candidates;
				const float d = (p - near).Length() + 2.0f * std::fabs(p.z - near.z);
				if (d < best)
				{
					best = d;
					spot = p;
				}
			}
		}
	if (why != nullptr && whySize > 0)
		snprintf(why, whySize, "surfaces=%d blocked=%d not_factory=%d bounds=(%.0f %.0f %.0f)-(%.0f %.0f %.0f)",
			surfaces, blocked, notFactory, mins.x, mins.y, mins.z, maxs.x, maxs.y, maxs.z);
	return candidates > 0;
}

// Waiting spots claimed by the vehicles of a team (front support, APC park, staging, push-hold).
// Backed by the shared PushSlotRegistry contract (bot_empires_vehicle_push_contract.h) for
// deterministic slot priority and anti-pingpong ownership.
EmpiresVehiclePushContract::PushSlotRegistry g_waitSpotRegistry;
EmpiresVehicleFlagCap::FlagCaptureSlotRegistry g_flagCapRegistry;
EmpiresVehicleGateWall::VehicleUnreachableGoalCache g_vehicleUnreachableGoals;

void ClaimWaitSpot(int team, int vehicle, const Vector& spot, float now,
	bool holding, bool crowdedFallback, float* outClaimedAt)
{
	if (!rcbot_empires_vehicle_spread_wait.GetBool() || vehicle <= 0)
		return;
	g_waitSpotRegistry.Claim(team, vehicle, spot.x, spot.y, spot.z, now, holding, crowdedFallback, outClaimedAt);
}

void ReleaseWaitSpot(int vehicle)
{
	g_waitSpotRegistry.Release(vehicle);
}

bool WaitSpotTaken(int team, int vehicle, const Vector& spot, float now)
{
	if (!rcbot_empires_vehicle_spread_wait.GetBool())
		return false;
	return g_waitSpotRegistry.IsTakenForNewCandidate(team, vehicle, spot.x, spot.y, now, kWaitSpotSpacing);
}

bool WaitSpotOutranked(int team, int vehicle, const Vector& spot,
	bool holding, bool crowdedFallback, float claimedAt, float now)
{
	if (!rcbot_empires_vehicle_spread_wait.GetBool())
		return false;
	return g_waitSpotRegistry.HasHigherPriorityConflict(
		team, vehicle, spot.x, spot.y, holding, crowdedFallback, claimedAt, now, kWaitSpotSpacing);
}

// Open flat ground for a vehicle: road under centre and corners, no solid in
// a vehicle-sized box above it.
bool VehicleSpotFree(const Vector& spot)
{
	static const float kCorners[][2] = {{0, 0}, {220, 220}, {220, -220}, {-220, 220}, {-220, -220}};
	for (const auto& c : kCorners)
		if (!GroundAt(spot + Vector(c[0], c[1], 0), spot.z))
			return false;
	if (enginetrace == nullptr)
		return true;
	Ray_t ray;
	ray.Init(spot + Vector(0, 0, 60), spot + Vector(0, 0, 61), Vector(-200, -200, 0), Vector(200, 200, 260));
	CTraceFilterNoPlayers filter;
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
	return !hit.startsolid && !hit.allsolid && hit.fraction >= 1.0f;
}

// TODO 8.4 (AP 5): APC-sized parking spot clearance (avoids rejecting tucked cover spots behind
// buildings/walls/ridges with the 440x440x320 debug-drop skybox used by VehicleSpotFree).
bool ApcParkSpotFree(const Vector& spot, float vehicleWidth)
{
	if (RCBotNavMesh::IsVehicleParkSpotClutteredByTrees(spot, vehicleWidth))
		return false;
	const float half = EmpiresVehicleAim::ApcParkClearanceHalf(vehicleWidth);
	const float corners[][2] = {{0.0f, 0.0f}, {half, half}, {half, -half}, {-half, half}, {-half, -half}};
	for (const auto& c : corners)
		if (!GroundAt(spot + Vector(c[0], c[1], 0.0f), spot.z))
			return false;
	if (enginetrace == nullptr)
		return true;
	Ray_t ray;
	const float lift = EmpiresVehicleAim::kApcParkTraceLift;
	ray.Init(spot + Vector(0.0f, 0.0f, lift), spot + Vector(0.0f, 0.0f, lift + 1.0f),
		Vector(-half, -half, 0.0f), Vector(half, half, EmpiresVehicleAim::kApcParkClearanceHeight));
	CTraceFilterNoPlayers filter;
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
	return !hit.startsolid && !hit.allsolid && hit.fraction >= 1.0f;
}

Vector VehicleDriverWorldSeatPos(edict_t* driverEdict, const Vector& vehicleOrigin)
{
	if (driverEdict != nullptr && !driverEdict->IsFree() && playerinfomanager != nullptr)
	{
		IPlayerInfo* info = playerinfomanager->GetPlayerInfo(driverEdict);
		if (info != nullptr && info->IsConnected())
		{
			const Vector seat = info->GetAbsOrigin();
			if (seat.IsValid() && (seat - vehicleOrigin).Length() <= 260.0f)
				return seat;
		}
	}
	return vehicleOrigin + Vector(0.0f, 0.0f, 44.0f);
}

bool IsPointInsideCapPointBrush(edict_t* capEdict, const CEmpiresMod::CapturePointObservation& pt,
	const Vector& worldPt, float xyInset)
{
	auto aabbContains = [&](const Vector& p) -> bool {
		if (!pt.captureBoundsKnown)
			return false;
		return p.x >= pt.captureMins.x && p.x <= pt.captureMaxs.x &&
			p.y >= pt.captureMins.y && p.y <= pt.captureMaxs.y &&
			p.z >= pt.captureMins.z - 8.0f && p.z <= pt.captureMaxs.z + 8.0f;
	};
	auto pointInside = [&](const Vector& p) -> bool {
		if (pt.captureBoundsKnown && !aabbContains(p))
			return false;
		if (capEdict != nullptr && !capEdict->IsFree() && capEdict->GetIServerEntity() != nullptr &&
			enginetrace != nullptr)
		{
			Ray_t ray;
			ray.Init(p, p + Vector(0.0f, 0.0f, 1.0f));
			trace_t tr;
			enginetrace->ClipRayToEntity(ray, MASK_ALL, capEdict->GetIServerEntity(), &tr);
			return tr.startsolid || tr.allsolid;
		}
		return aabbContains(p);
	};
	if (!pointInside(worldPt))
		return false;
	if (xyInset > 1.0f)
	{
		static const float kDirs[4][2] = { { 1.0f, 0.0f }, { -1.0f, 0.0f }, { 0.0f, 1.0f }, { 0.0f, -1.0f } };
		for (int i = 0; i < 4; ++i)
		{
			if (!pointInside(worldPt + Vector(kDirs[i][0] * xyInset, kDirs[i][1] * xyInset, 0.0f)))
				return false;
		}
	}
	return true;
}

bool ReleaseVehicleOverhangTrap(EmpiresVehicleBrain& v, const Vector& origin, float now, int userId, const char* where)
{
	if (!v.overhang.MayRelease(now))
		return false;
	const int released = RCBotNavMesh::ReleaseVehicleHeightBlocksNear(origin,
		EmpiresVehicleClearance::kOverhangReleaseRadiusHU);
	if (released <= 0)
		return false;
	v.overhang.OnReleased(now);
	RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle stage=1 reason=overhang-trap userid=%d veh=%d where=%s released=%d pos=(%.0f %.0f %.0f)\n",
		userId, v.vehicleIndex, where, released, origin.x, origin.y, origin.z);
	return true;
}

bool VehicleCapSpotFree(const Vector& spot, float vehicleWidth, float clearanceHeight,
	float waterDepth, const edict_t* selfVehicle)
{
	const float half = (std::max)(68.0f, (std::min)(125.0f, vehicleWidth * 0.5f + 12.0f));
	const float corners[5][2] = {
		{ 0.0f, 0.0f }, { half, half }, { half, -half }, { -half, half }, { -half, -half }
	};
	for (const auto& c : corners)
	{
		if (!GroundAt(spot + Vector(c[0], c[1], 0.0f), spot.z))
			return false;
	}
	if (enginetrace == nullptr)
		return true;
	const Vector waterProbe = spot + Vector(0.0f, 0.0f, (std::max)(1.0f, waterDepth));
	if ((enginetrace->GetPointContents(waterProbe) & MASK_WATER) != 0)
		return false;
	class CTraceFilterCapSpot : public CTraceFilter
	{
	public:
		explicit CTraceFilterCapSpot(const edict_t* skip) : m_skip(skip) {}
		bool ShouldHitEntity(IHandleEntity* handle, int) override
		{
			if (handle == nullptr)
				return false;
			if (staticpropmgr != nullptr && staticpropmgr->IsStaticProp(handle))
				return true;
			IServerUnknown* unk = static_cast<IServerUnknown*>(handle);
			IServerNetworkable* net = unk != nullptr ? unk->GetNetworkable() : nullptr;
			edict_t* e = net != nullptr ? net->GetEdict() : nullptr;
			if (e == nullptr || e == m_skip)
				return false;
			const int idx = engine != nullptr ? engine->IndexOfEdict(e) : 0;
			if (idx >= 1 && gpGlobals != nullptr && idx <= gpGlobals->maxClients)
				return false;
			// Ignore vehicles here: friendly capturer separation is enforced by
			// FlagCaptureSlotRegistry::IsSpotSpacingClear, and an enemy vehicle parked on a flag
			// must not cause the flag to look geometrically unreachable for 30 s.
			if (IsClass(e, "emp_vehicle"))
				return false;
			return true;
		}
	private:
		const edict_t* m_skip = nullptr;
	};
	const float boxHeight = (std::max)(140.0f, clearanceHeight - 36.0f);
	Ray_t ray;
	ray.Init(spot + Vector(0.0f, 0.0f, 36.0f), spot + Vector(0.0f, 0.0f, 37.0f),
		Vector(-half, -half, 0.0f), Vector(half, half, boxHeight));
	CTraceFilterCapSpot filter(selfVehicle);
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
	return !hit.startsolid && !hit.allsolid && hit.fraction >= 1.0f;
}

bool EnemyCommanderOrigin(int enemyTeam, Vector& out)
{
	const char* cls = enemyTeam == 2 ? "emp_nf_commander" : "emp_imp_commander";
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (IsClass(e, cls))
		{
			out = CBotGlobals::entityOrigin(e);
			return true;
		}
	}
	return false;
}

bool DebugBuildVehicles()
{
	ConVar* var = g_pCVar != nullptr ? g_pCVar->FindVar("emp_sv_debug_build_vehicles") : nullptr;
	return var != nullptr && var->GetInt() != 0;
}

Vector EntityCenter(edict_t* e)
{
	Vector origin = CBotGlobals::entityOrigin(e);
	if (e != nullptr && e->GetCollideable() != nullptr)
	{
		Vector mins, maxs;
		e->GetCollideable()->WorldSpaceSurroundingBounds(&mins, &maxs);
		if (maxs.z > mins.z)
		{
			Vector centre = (mins + maxs) * 0.5f;
			// Infantry: aim at solid upper chest (~49 HU standing, ~22 HU crouching) instead of
			// 50% (36 HU = leg gap), where the cannon convergence ray passes between a stationary
			// soldier's legs onto the ground behind him and shifts offset MGs off target.
			const int entIndex = engine != nullptr ? engine->IndexOfEdict(e) : -1;
			if (gpGlobals != nullptr && entIndex >= 1 && entIndex <= gpGlobals->maxClients)
			{
				centre.z = mins.z + EmpiresVehicleAim::InfantryAimHeight(maxs.z - mins.z);
				return centre;
			}
			// Building bounds reach far below the ground (map refinery 132: z -326..32, ground -190):
			// the box centre sat 40 HU above ground and shells hit the pad in front (run 125847:
			// 11 cannon shots, refinery stayed 150/150). Aim halfway between origin and roof, except
			// repair pads whose tall crane arm pulls box-mid 150 HU into empty air (TODO 24).
			const char* cls = e->GetClassName();
			if (cls != nullptr && std::strncmp(cls, "emp_building_", 13) == 0 && maxs.z > origin.z)
				centre.z = EmpiresVehicleAim::BuildingAimZ(cls, origin.z, mins.z, maxs.z);
			return centre;
		}
	}
	return origin + Vector(0, 0, 40);
}

// TODO 59: Check ALL seats of an emp_vehicle (0..ChassisTotalSeats-1) for any living occupant.
// How far the gun of a vehicle points past a spot, in degrees of yaw (turret, else hull + 90).
float EmpiresVehicleGunYawError(const edict_t* vehicle, const Vector& from, const Vector& spot)
{
	if (vehicle == nullptr || engine == nullptr || gpGlobals == nullptr)
		return 180.0f;
	const float want = YawTo(from, spot);
	int turretIndex = -1;
	if (EmpiresPropCache::ReadEntityHandle(vehicle, "m_hTurret", 0, turretIndex) &&
		turretIndex > 0 && turretIndex < gpGlobals->maxEntities)
	{
		edict_t* turret = engine->PEntityOfEntIndex(turretIndex);
		if (turret != nullptr && !turret->IsFree() && turret->GetCollideable() != nullptr)
			return EmpiresVehicleAim::YawErrorDeg(turret->GetCollideable()->GetCollisionAngles().y, want);
	}
	edict_t* hull = const_cast<edict_t*>(vehicle);
	return hull->GetCollideable() != nullptr ?
		EmpiresVehicleAim::YawErrorDeg(hull->GetCollideable()->GetCollisionAngles().y + 90.0f, want) : 180.0f;
}

bool EmpiresVehicleHasLivingOccupant(const CBotEmpires* bot, const edict_t* vehicle)
{
	if (vehicle == nullptr || vehicle->IsFree() || engine == nullptr || gpGlobals == nullptr)
		return false;
	const int chassis = EmpiresVehicleReadInt(bot, vehicle, "m_iChassis", -1);
	const int seats = IsCommanderChassis(chassis) ? 1 : EmpiresHumanFeel::ChassisTotalSeats(chassis);
	const int scan = seats > 0 ? seats : 8;
	for (int s = 0; s < scan && s < 8; ++s)
	{
		int occ = -1;
		if (!EmpiresPropCache::ReadEntityHandle(vehicle, "m_hPassengers", s, occ) ||
			occ <= 0 || occ > gpGlobals->maxClients)
			continue;
		edict_t* pe = engine->PEntityOfEntIndex(occ);
		if (pe != nullptr && !pe->IsFree() && CBotGlobals::entityIsAlive(pe) &&
			!EmpiresPlayerLifeStateDead(pe))
		{
			return true;
		}
	}
	return false;
}

// TODO 57: True when any living emp_vehicle (friendly/enemy, human/bot) currently occupies
// the VF spawn bay so another buyer waits cleanly in queue instead of hitting #emp_vehicle_blocked.
bool IsFactoryBayBlockedByVehicle(const CBotEmpires* bot, edict_t* factory, int* outBlockerIndex)
{
	if (outBlockerIndex != nullptr)
		*outBlockerIndex = -1;
	if (factory == nullptr || factory->IsFree() || engine == nullptr || gpGlobals == nullptr)
		return false;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (!IsClass(e, "emp_vehicle") || !EmpiresVehicleAlive(bot, e))
			continue;
		if (IsNearFactoryBay(factory, CBotGlobals::entityOrigin(e), 280.0f))
		{
			if (outBlockerIndex != nullptr)
				*outBlockerIndex = i;
			return true;
		}
	}
	return false;
}

// TODO 56: Detect whether this map is a commanderless Vehicle Factory arena (e.g. emp_vehicletraining_2013),
// an escort/assault objective map (as_escort / emp_escort), or a standard CV match.
EmpiresTeamEconomy::VehicleMapMode DetectEmpiresVehicleMapMode(const CBotEmpires* bot, int team)
{
	const int cvarMode = rcbot_empires_vehicle_arena_mode.GetInt();
	const char* mapName = gpGlobals != nullptr ? STRING(gpGlobals->mapname) : nullptr;
	if (cvarMode == 0 || cvarMode == 1)
		return EmpiresTeamEconomy::ClassifyVehicleMapMode(mapName, false, true, true, cvarMode);
	bool hasAnyCv = false;
	bool ownHasVf = false;
	bool enemyHasVf = false;
	const int enemyTeam = (team == EMP_TEAM_NF) ? EMP_TEAM_BE : EMP_TEAM_NF;
	if (engine != nullptr && gpGlobals != nullptr)
	{
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			const char* cls = e->GetClassName();
			if (std::strcmp(cls, "emp_nf_commander") == 0 || std::strcmp(cls, "emp_imp_commander") == 0 ||
				(std::strcmp(cls, "emp_vehicle") == 0 && IsCommanderChassis(EmpiresVehicleReadInt(bot, e, "m_iChassis", -1))))
			{
				hasAnyCv = true;
			}
			else if (std::strncmp(cls, "emp_building_", 13) == 0 &&
				std::strstr(cls, "vehiclefactory") != nullptr &&
				EmpiresVehicleReadInt(bot, e, "m_iHealth", 1) > 0)
			{
				int bTeam = EmpiresVehicleReadInt(bot, e, "m_iTeamNum", -1);
				if (bTeam != EMP_TEAM_NF && bTeam != EMP_TEAM_BE)
					bTeam = std::strncmp(cls, "emp_building_nf_", 16) == 0 ? EMP_TEAM_NF :
						(std::strncmp(cls, "emp_building_imp_", 17) == 0 ? EMP_TEAM_BE : -1);
				if (bTeam == team)
					ownHasVf = true;
				else if (bTeam == enemyTeam)
					enemyHasVf = true;
			}
		}
	}
	return EmpiresTeamEconomy::ClassifyVehicleMapMode(mapName, hasAnyCv, ownHasVf, enemyHasVf, cvarMode);
}
} // namespace EmpiresVehicleInternal

// Run-over decision for an armed vehicle against a soldier on foot (TODO from human test 26.11.).
// Starts when the MG fired 2 s at him without damage, or he stands below the gun's reach (pitch
// limit), and the straight way is short, level and has ground; lasts up to 6 s, then the soldier is
// left alone for 10 s (stall-escalate stage 3) so the tank does not chase him across the map.
bool CBotEmpires::wantEmpiresRunOver(EmpiresVehicleBrain& v, edict_t* target, const Vector& targetAt,
	const Vector& origin, float now, int userId)
{
	const int idx = engine->IndexOfEdict(target);
	if (!rcbot_empires_vehicle_runover.GetBool() || v.commanderCV || idx < 1 || idx > gpGlobals->maxClients)
	{
		v.runOverTarget = -1;
		return false;
	}
	const float distance = Dist2D(origin, targetAt);
	const bool reachable = distance < 1500.0f && std::fabs(targetAt.z - origin.z) < 120.0f &&
		SafeHeading(origin, YawTo(origin, targetAt), (std::min)(distance + 200.0f, 1200.0f));
	if (v.runOverTarget == idx)
	{
		if (now < v.runOverUntil && reachable)
			return true;
		RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-mg userid=%d stage=3 reason=run-over-%s target=%d dist=%.0f\n",
			userId, reachable ? "timeout" : "unreachable", idx, distance);
		v.fireBlockedSkipTarget = idx;
		v.fireBlockedSkipUntil = now + 10.0f;
		v.target = nullptr;
		v.nextTargetPick = now;
		v.runOverTarget = -1;
		return false;
	}
	const bool noHit = v.mgEngTarget == idx && v.mgEngHp0 > 0 && v.mgEngHpLast >= v.mgEngHp0 && v.mgEngFired >= 2.0f;
	const bool belowGun = now < v.pitchLimitUntil && v.pitchLimitDown;
	if (!EmpiresVehicleAim::ShouldRunOverInfantryNow(noHit, belowGun, v.weaponsKnown,
		v.weaponAntiInfMgLeft, v.weaponHeavyLeft, distance) || !reachable)
		return false;
	v.runOverTarget = idx;
	v.runOverUntil = now + 6.0f;
	const char* runOverWhy = noHit ? "no-damage" : (belowGun ? "below-gun" : "no-anti-inf-mg");
	RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-mg userid=%d stage=2 reason=run-over target=%d dist=%.0f "
		"why=%s fired=%.1f\n", userId, idx, distance, runOverWhy, v.mgEngFired);
	return true;
}


bool CBotEmpires::isEmpiresBillNye() const
{
	int team = rcbot_empires_billnye.GetInt();
	if (team == -1)
	{
		const char* map = gpGlobals != nullptr ? STRING(gpGlobals->mapname) : nullptr;
		if (map == nullptr || std::strstr(map, "rainbowroad") == nullptr)
			return false;
		team = 2;
	}
	if (team != 2 && team != 3)
		return false;
	if (CClassInterface::getTeam(m_pEdict) != team)
		return false;

	// The first living Scout bot of that team is Bill Nye.
	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		CBot* bot = CBots::getBot(slot);
		if (bot == nullptr || !bot->inUse() || bot->getEdict() == nullptr ||
			CClassInterface::getTeam(bot->getEdict()) != team)
			continue;
		CBotEmpires* candidate = static_cast<CBotEmpires*>(bot);
		int classId = -1;
		bool desired = false, desiredKnown = false;
		const char* prop = nullptr;
		if (!candidate->readEmpiresClass(candidate->getEdict(), classId, desired,
			desiredKnown, prop) || classId != 0)
			continue;
		return candidate == this;
	}
	return false;
}

void CBotEmpires::resetEmpiresVehicle(const char* reason, float cooldown)
{
	if (m_vehicle.stage == EmpiresVehicleStage::REPAIR_ASSIST && m_pButtons != nullptr)
		m_pButtons->letGo(IN_ATTACK);
	if (m_vehicle.stage != EmpiresVehicleStage::NONE)
		RCBOT_DIAG("[RCBOT2] vehicle reset userid=%d stage=%s reason=%s cooldown=%.0f\n",
			engine->GetPlayerUserId(m_pEdict), StageName(m_vehicle.stage), reason, cooldown);
	if (g_obstacleTest.active && g_obstacleTest.userId == engine->GetPlayerUserId(m_pEdict))
	{
		RCBOT_DIAG("[RCBOT2] vehicle obstacle abort userid=%d reason=%s t=%.2f\n", g_obstacleTest.userId, reason,
			gpGlobals->curtime - g_obstacleTest.placedAt);
		g_obstacleTest.active = false;
	}
	if (m_pEdict != nullptr && !m_pEdict->IsFree() && engine != nullptr)
	{
		const int resetTeam = getTeam();
		const int resetUid = engine->GetPlayerUserId(m_pEdict);
		if (resetTeam >= 0 && resetTeam < EmpiresTeamEconomy::kTeams)
		{
			EmpiresTeamEconomy::TeamState& ts = EmpiresTeamEconomy::Team(resetTeam);
			EmpiresTeamEconomy::ReleaseOpeningJeepReservation(ts, resetUid);
			EmpiresTeamEconomy::ReleaseFactoryBay(ts.factoryBay, resetUid, gpGlobals->curtime, false);
		}
	}
	if (m_vehicle.vehicleIndex > 0)
	{
		ReleaseWaitSpot(m_vehicle.vehicleIndex);
		g_flagCapRegistry.Release(m_vehicle.vehicleIndex);
	}
	const float now = gpGlobals->curtime;
	const int failures = m_vehicle.failures;
	const int abandonedVehicle = m_vehicle.abandonedVehicle;
	const float abandonedUntil = m_vehicle.abandonedUntil;
	const float buyRollCooldownUntil = m_vehicle.buyRollCooldownUntil;
	const float squadRideCooldownUntil = m_vehicle.squadRideCooldownUntil;
	m_vehicle = EmpiresVehicleBrain();
	m_vehicle.failures = failures;
	m_vehicle.abandonedVehicle = abandonedVehicle;
	m_vehicle.abandonedUntil = abandonedUntil;
	m_vehicle.buyRollCooldownUntil = buyRollCooldownUntil;
	m_vehicle.squadRideCooldownUntil = squadRideCooldownUntil;
	m_vehicle.cooldownUntil = now + cooldown;
	m_vehicle.nextDecision = now + 1.0f;
}

bool CBotEmpires::applyEmpiresVehicleCommand(CBotCmd& command)
{
	switch (m_vehicle.stage)
	{
	case EmpiresVehicleStage::BUYING:
	case EmpiresVehicleStage::ENTERING:
	case EmpiresVehicleStage::STUN_THROW:
		break;
	case EmpiresVehicleStage::DRIVING:
	case EmpiresVehicleStage::STUN_EXIT:
	case EmpiresVehicleStage::GIVE_UP_EXIT:
		// Once the bot has left or respawned out of the vehicle (e.g. instant respawn on foot
		// between 33 Hz modThink ticks), never slam stale driving move/view/buttons onto the foot cmd.
		if (EmpiresVehiclePlayerVehicle(this, m_pEdict) < 0)
			return false;
		break;
	case EmpiresVehicleStage::REPAIR_ASSIST:
		// REPAIR_ASSIST is an on-foot engineer action: movement (setMoveTo / haltEmpiresFootLocomotion),
		// crisp kit look (applyCustomLookAngles + m_vViewAngles), weld fire (primaryAttack), and
		// weaponselect flow through the normal foot command pipeline without clobbering alterOutgoingUserCmd().
		return false;
	default:
		return false;
	}
	command.forwardmove = m_vehicle.forward;
	command.sidemove = m_vehicle.side;
	command.upmove = 0.0f;
	command.buttons = m_vehicle.buttons;
	// In BUYING (on-foot console commands inside the VF), acquire already drives look smoothly
	// via setLookVector/LOOK_VECTOR; do not clobber the smoothed foot viewangles with m_vehicle.view.
	if (m_vehicle.stage != EmpiresVehicleStage::BUYING)
		command.viewangles = m_vehicle.view;
	if (m_vehicle.stage == EmpiresVehicleStage::STUN_THROW)
		command.weaponselect = m_iSelectWeapon;
	return true;
}

// A living bot on foot with no world floor within 2000 below and no navmesh area
// within 1500 for 2 s has nothing to plan from (fell off rainbowroad): respawn.
void CBotEmpires::tickEmpiresVoidSuicide()
{
	if (gpGlobals == nullptr || engine == nullptr || enginetrace == nullptr || helpers == nullptr || m_pEdict == nullptr ||
		m_pEdict->IsFree())
		return;
	const float now = gpGlobals->curtime;
	if (!isAlive() || m_pPlayerInfo == nullptr || m_pPlayerInfo->IsDead() ||
		!RCBotNavMesh::IsLoaded() || m_vehicle.stage != EmpiresVehicleStage::NONE ||
		commanderVehicleEntryActive() || m_commanderEntry.stage != 0 ||
		EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
	{
		m_voidWatch.since = -1.0f;
		m_voidWatch.killed = false;
		return;
	}
	if (now < m_voidWatch.nextCheck)
		return;
	m_voidWatch.nextCheck = now + 1.0f;
	const Vector pos = getOrigin();
	Ray_t ray;
	ray.Init(pos, pos - Vector(0, 0, 2000.0f));
	CTraceFilterWorldOnly filter;
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &filter, &hit);
	Vector mesh;
	const bool floor = hit.fraction < 1.0f || hit.startsolid || hit.allsolid;
	if (floor || RCBotNavMesh::ClosestPointOnMesh(pos, 1500.0f, mesh))
	{
		m_voidWatch.since = -1.0f;
		m_voidWatch.killed = false;
		return;
	}
	if (m_voidWatch.since < 0.0f)
		m_voidWatch.since = now;
	if (now - m_voidWatch.since < 2.0f || m_voidWatch.killed)
		return;
	m_voidWatch.killed = true;
	RCBOT_DIAG("[RCBOT2] void-suicide userid=%d pos=(%.0f %.0f %.0f)\n", engine->GetPlayerUserId(m_pEdict),
		pos.x, pos.y, pos.z);
	helpers->ClientCommand(m_pEdict, "kill\n");
}

bool EmpiresEngibotWithinLeash(const edict_t* player, const Vector& at); // bot_empires_engibot.cpp

namespace EmpiresVehicleInternal
{
bool IsCommandVehicleEntity(const CBotEmpires* bot, const edict_t* e)
{
	if (e == nullptr || e->IsFree())
		return false;
	if (IsClass(e, "emp_nf_commander") || IsClass(e, "emp_imp_commander"))
		return true;
	return bot != nullptr && IsClass(e, "emp_vehicle") &&
		IsCommanderChassis(EmpiresVehicleReadInt(bot, e, "m_iChassis", -1));
}

// Wave 3 (Task 1): Real 100-HU engineer kit ray trace (matches CWeaponNFEngineerKit::PrimaryAttack
// 0x3cf448: 100 HU length, MASK_SHOT | CONTENTS_GRATE = 0x4600400b). Uses ClipRayToEntity directly
// against the vehicle's real VPhysics hull (avoiding the plugin CTraceFilterSimple CONTENTS_MONSTER
// quirk) plus a world-occlusion check. Returns true only when the actual kit beam hits `vehicle`
// (rejects empty air inside an overhanging OBB such as tank barrels or AFV hulls).
// Wave 5: per-bot cache for FindVehicleKitAimPoint and FindVehicleRealSurfaceOnSide (~0.45 s within 12 HU / 5 deg).
EmpiresPerf::RepairAimCacheEntry s_kitAimCache[RCBOT_MAXPLAYERS + 1];
EmpiresPerf::RepairAimCacheEntry s_realSurfaceCache[RCBOT_MAXPLAYERS + 1];

bool FindVehicleKitAimPoint(edict_t* self, edict_t* vehicle, const Vector& eye,
	const Vector& preferredFace, const Vector& hullCenter, Vector& outAim, float* outHitDist)
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::RepairAim);
	if (outHitDist != nullptr)
		*outHitDist = 999.0f;
	if (enginetrace == nullptr || self == nullptr || vehicle == nullptr || vehicle->IsFree() ||
		vehicle->GetIServerEntity() == nullptr)
		return false;

	const int botIdx = engine != nullptr ? engine->IndexOfEdict(self) : -1;
	const int vehIdx = engine != nullptr ? engine->IndexOfEdict(vehicle) : -1;
	const int vehSerial = static_cast<int>(vehicle->m_NetworkSerialNumber);
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	const Vector vehOrigin = CBotGlobals::entityOrigin(vehicle);
	const float vehYaw = vehicle->GetCollideable() != nullptr ? vehicle->GetCollideable()->GetCollisionAngles().y : 0.0f;
	const bool useCache = rcbot_empires_ray_lookahead_cache.GetBool() &&
		botIdx > 0 && botIdx <= RCBOT_MAXPLAYERS && vehIdx > 0;
	if (useCache)
	{
		const EmpiresPerf::RepairAimCacheEntry& c = s_kitAimCache[botIdx];
		if (c.Matches(vehIdx, vehSerial, now, eye.x, eye.y, eye.z,
			vehOrigin.x, vehOrigin.y, vehOrigin.z, vehYaw,
			preferredFace.x, preferredFace.y, preferredFace.z))
		{
			if (c.hit)
			{
				outAim = Vector(c.outAim[0], c.outAim[1], c.outAim[2]);
				if (outHitDist != nullptr)
					*outHitDist = c.outHitDist;
			}
			return c.hit;
		}
	}

	auto storeKitCache = [&](const bool ok) -> bool {
		if (useCache)
		{
			EmpiresPerf::RepairAimCacheEntry& c = s_kitAimCache[botIdx];
			c.valid = true;
			c.vehicleIndex = vehIdx;
			c.vehicleSerial = vehSerial;
			c.cachedAt = now;
			c.botEye[0] = eye.x; c.botEye[1] = eye.y; c.botEye[2] = eye.z;
			c.vehOrigin[0] = vehOrigin.x; c.vehOrigin[1] = vehOrigin.y; c.vehOrigin[2] = vehOrigin.z;
			c.vehYaw = vehYaw;
			c.preferredFace[0] = preferredFace.x; c.preferredFace[1] = preferredFace.y; c.preferredFace[2] = preferredFace.z;
			c.hit = ok;
			c.outAim[0] = outAim.x; c.outAim[1] = outAim.y; c.outAim[2] = outAim.z;
			c.outHitDist = outHitDist != nullptr ? *outHitDist : 999.0f;
		}
		return ok;
	};

	constexpr float kKitReach = 94.0f; // 6 HU safety margin inside game's 100 HU trace
	constexpr int kKitMask = MASK_SHOT | CONTENTS_GRATE;
	CTraceFilterWorldOnly worldOnly;

	auto probeDir = [&](Vector dir) -> bool {
		const float len = dir.Length();
		if (len <= 1.0e-3f)
			return false;
		dir /= len;
		Ray_t ray;
		ray.Init(eye, eye + dir * kKitReach);
		trace_t hit;
		enginetrace->ClipRayToEntity(ray, kKitMask, vehicle->GetIServerEntity(), &hit);
		if (hit.fraction >= 1.0f)
			return false;
		// When the engineer is pressed directly against the hull (startsolid), step the ray start
		// back 12 HU to verify the beam enters the real chassis rather than grazing empty air.
		if (hit.startsolid)
		{
			Ray_t backRay;
			backRay.Init(eye - dir * 12.0f, eye + dir * kKitReach);
			enginetrace->ClipRayToEntity(backRay, kKitMask, vehicle->GetIServerEntity(), &hit);
			if (hit.fraction >= 1.0f)
				return false;
		}
		trace_t world;
		enginetrace->TraceRay(ray, kKitMask, &worldOnly, &world);
		if (world.fraction < hit.fraction)
			return false;
		const float hitDist = hit.fraction * kKitReach;
		outAim = eye + dir * (hitDist + 4.0f);
		if (outHitDist != nullptr)
			*outHitDist = hitDist;
		return true;
	};

	const Vector nearest = NearestOnVehicle(vehicle, eye);
	const Vector candidates[] = {
		preferredFace,
		preferredFace + Vector(0.0f, 0.0f, -16.0f),
		preferredFace + Vector(0.0f, 0.0f, 16.0f),
		nearest,
		hullCenter,
		hullCenter + Vector(0.0f, 0.0f, -16.0f),
		hullCenter + Vector(0.0f, 0.0f, 16.0f),
	};
	for (const Vector& c : candidates)
		if (probeDir(c - eye))
			return storeKitCache(true);

	const float baseYaw = std::atan2(hullCenter.y - eye.y, hullCenter.x - eye.x);
	for (const float yawOff : {0.0f, -0.25f, 0.25f, -0.5f, 0.5f})
		for (const float rise : {0.0f, -0.25f, -0.5f, 0.25f})
			if (probeDir(Vector(std::cos(baseYaw + yawOff), std::sin(baseYaw + yawOff), rise)))
				return storeKitCache(true);

	return storeKitCache(false);
}

bool FindVehicleRealSurfaceOnSide(edict_t* self, edict_t* vehicle, const Vector& fromOutside,
	const Vector& hullCenter, Vector& outSurface)
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::RepairAim);
	if (enginetrace == nullptr || vehicle == nullptr || vehicle->IsFree() ||
		vehicle->GetIServerEntity() == nullptr)
		return false;
	const int botIdx = (engine != nullptr && self != nullptr) ? engine->IndexOfEdict(self) : -1;
	const int vehIdx = engine != nullptr ? engine->IndexOfEdict(vehicle) : -1;
	const int vehSerial = static_cast<int>(vehicle->m_NetworkSerialNumber);
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	const Vector vehOrigin = CBotGlobals::entityOrigin(vehicle);
	const float vehYaw = vehicle->GetCollideable() != nullptr ? vehicle->GetCollideable()->GetCollisionAngles().y : 0.0f;
	const bool useCache = rcbot_empires_ray_lookahead_cache.GetBool() &&
		botIdx > 0 && botIdx <= RCBOT_MAXPLAYERS && vehIdx > 0;
	if (useCache)
	{
		const EmpiresPerf::RepairAimCacheEntry& c = s_realSurfaceCache[botIdx];
		if (c.Matches(vehIdx, vehSerial, now, fromOutside.x, fromOutside.y, fromOutside.z,
			vehOrigin.x, vehOrigin.y, vehOrigin.z, vehYaw,
			hullCenter.x, hullCenter.y, hullCenter.z))
		{
			if (c.hit)
				outSurface = Vector(c.outAim[0], c.outAim[1], c.outAim[2]);
			return c.hit;
		}
	}
	const Vector start(fromOutside.x, fromOutside.y, hullCenter.z);
	Ray_t ray;
	ray.Init(start, hullCenter);
	trace_t tr;
	enginetrace->ClipRayToEntity(ray, MASK_SHOT | CONTENTS_GRATE, vehicle->GetIServerEntity(), &tr);
	const bool ok = !tr.startsolid && tr.fraction < 1.0f;
	if (ok)
		outSurface = tr.endpos;
	if (useCache)
	{
		EmpiresPerf::RepairAimCacheEntry& c = s_realSurfaceCache[botIdx];
		c.valid = true;
		c.vehicleIndex = vehIdx;
		c.vehicleSerial = vehSerial;
		c.cachedAt = now;
		c.botEye[0] = fromOutside.x; c.botEye[1] = fromOutside.y; c.botEye[2] = fromOutside.z;
		c.vehOrigin[0] = vehOrigin.x; c.vehOrigin[1] = vehOrigin.y; c.vehOrigin[2] = vehOrigin.z;
		c.vehYaw = vehYaw;
		c.preferredFace[0] = hullCenter.x; c.preferredFace[1] = hullCenter.y; c.preferredFace[2] = hullCenter.z;
		c.hit = ok;
		c.outAim[0] = outSurface.x; c.outAim[1] = outSurface.y; c.outAim[2] = outSurface.z;
	}
	return ok;
}

bool VehicleNeedsBaseRepair(const CBotEmpires* bot, edict_t* e, float maxSpeed, int& worstSide, bool& armorDamaged,
	bool alreadyRepairing, bool explicitGuard, bool otherWorkPending)
{
	worstSide = -1;
	armorDamaged = false;
	if (bot == nullptr || e == nullptr || e->IsFree() || !IsRepairableVehicleClass(e) || !EmpiresVehicleAlive(bot, e))
		return false;
	if (EmpiresVehicleExceedsSpeed(e, maxSpeed))
		return false;
	float hp = -1.0f, maxHp = -1.0f;
	const bool hpKnown = ReadVehicleHealth(e, hp) && ReadVehicleMaxHealth(e, maxHp) && hp > 0.0f && maxHp > 0.0f;
	const bool hullDamaged = hpKnown && hp < maxHp - 0.5f;
	const float hullFrac = hpKnown ? hp / maxHp : 1.0f;
	float worstArmorFrac = 1.0f;
	for (int k = 0; k < 4; ++k)
	{
		const int sideMax = ReadMaxArmorSide(bot, e, k);
		if (sideMax <= 0)
			continue;
		const int a = ReadArmorSide(e, k);
		// Wave 8: sideMax = m_iArmorInches[k] * m_iMaxArmorHealth, so a == 0 (blown-off armor!)
		// and partial plates (e.g. 260/1000 on CV) are all accurately detected.
		if (a >= 0 && a < sideMax)
		{
			armorDamaged = true;
			const float frac = static_cast<float>(a) / static_cast<float>(sideMax);
			if (worstSide < 0 || frac < worstArmorFrac)
			{
				worstArmorFrac = frac;
				worstSide = k;
			}
		}
	}
	if (IsCommandVehicleEntity(bot, e))
	{
		return EmpiresVehicleLoadout::ShouldRepairCommandVehicle(
			hullFrac, armorDamaged ? worstArmorFrac : 1.0f, alreadyRepairing, explicitGuard, otherWorkPending,
			rcbot_empires_cv_repair_threshold.GetFloat());
	}
	return hullDamaged || armorDamaged;
}

bool HasDamagedCombatVehicleInLeash(const CBotEmpires* bot, int team, const edict_t* exclude)
{
	if (bot == nullptr || engine == nullptr || gpGlobals == nullptr)
		return false;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e == exclude || e->IsFree() || !IsRepairableVehicleClass(e) ||
			IsCommandVehicleEntity(bot, e) || EmpiresVehicleReadInt(bot, e, "m_iTeamNum", -1) != team)
			continue;
		if (!EmpiresEngibotWithinLeash(bot->getEdict(), CBotGlobals::entityOrigin(e)))
			continue;
		int side = -1;
		bool armor = false;
		if (VehicleNeedsBaseRepair(bot, e, 120.0f, side, armor))
			return true;
	}
	return false;
}

edict_t* FindBaseVehicleForEngibotRepair(CBotEmpires* bot, int team, int& worstSide, bool& armorDamaged)
{
	worstSide = -1;
	armorDamaged = false;
	if (bot == nullptr || engine == nullptr || gpGlobals == nullptr)
		return nullptr;
	std::vector<Vector> pads;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
			continue;
		const char* cls = e->GetClassName();
		if (std::strncmp(cls, "emp_building_", 13) == 0 && std::strstr(cls, "repair") != nullptr &&
			CClassInterface::getTeam(e) == team)
			pads.push_back(CBotGlobals::entityOrigin(e));
	}
	const bool pendingBuildings = EmpiresEngibotHasPendingBuildingWork(bot, team);
	const bool pendingCombatVeh = HasDamagedCombatVehicleInLeash(bot, team);
	const Vector origin = bot->getOrigin();
	edict_t* best = nullptr;
	bool bestIsCv = true;
	bool bestOnPad = false;
	float bestDist = 1.0e9f;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || !IsRepairableVehicleClass(e) ||
			EmpiresVehicleReadInt(bot, e, "m_iTeamNum", -1) != team)
			continue;
		const Vector at = CBotGlobals::entityOrigin(e);
		if (!EmpiresEngibotWithinLeash(bot->getEdict(), at) || !bot->empiresRepairCallAllowed(e))
			continue;
		const bool isCv = IsCommandVehicleEntity(bot, e);
		int side = -1;
		bool armor = false;
		if (!VehicleNeedsBaseRepair(bot, e, 80.0f, side, armor, false, false, pendingBuildings || pendingCombatVeh))
			continue;
		bool onPad = false;
		for (const Vector& pad : pads)
			if (Dist2D(at, pad) < 450.0f)
			{
				onPad = true;
				break;
			}
		const float d = Dist2D(origin, at);
		const bool better = best == nullptr ||
			(!isCv && bestIsCv) ||
			(isCv == bestIsCv && ((onPad && !bestOnPad) || (onPad == bestOnPad && d < bestDist)));
		if (better)
		{
			best = e;
			bestIsCv = isCv;
			bestOnPad = onPad;
			bestDist = d;
			worstSide = side;
			armorDamaged = armor;
		}
	}
	return best;
}
} // namespace EmpiresVehicleInternal

void CBotEmpires::setEmpiresVehicleStage(EmpiresVehicleStage stage, float timeout)
{
	EmpiresVehicleBrain& v = m_vehicle;
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	const int userId = (engine != nullptr && m_pEdict != nullptr) ? engine->GetPlayerUserId(m_pEdict) : -1;
	const EmpiresVehicleStage prevStage = v.stage;
	RCBOT_DIAG("[RCBOT2] vehicle stage userid=%d %s->%s bill_nye=%d vehicle=%d\n", userId,
		StageName(v.stage), StageName(stage), v.billNye ? 1 : 0, v.vehicleIndex);
	v.stage = stage;
	v.stageSince = now;
	v.stageUntil = timeout > 0.0f ? now + timeout : 0.0f;
	if ((prevStage == EmpiresVehicleStage::NONE && stage != EmpiresVehicleStage::NONE) ||
		(stage == EmpiresVehicleStage::REPAIR_ASSIST && prevStage != EmpiresVehicleStage::REPAIR_ASSIST))
	{
		releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::VEHICLE, "vehicle");
		// Drop own director sector order immediately on vehicle takeover (incl. passenger-exit)
		// so commander_move never overlaps for 1 tick and foot buttons cannot leak into a seated cmd.
		if (stage != EmpiresVehicleStage::NONE && isEmpiresCommanderMoveActive() &&
			engine != nullptr && m_pEdict != nullptr &&
			EmpiresCommanderOrderIsOurs(getTeam(), engine->IndexOfEdict(m_pEdict)))
		{
			m_commanderMove.failed = true;
			m_commanderMove.stuck = false;
			cancelNavigationAttempt("vehicle-director-drop");
			if (m_pSchedules != nullptr)
				m_pSchedules->freeMemory();
			if (m_pNavigator != nullptr)
				m_pNavigator->clear();
		}
	}
	const bool stationaryOrSeatedStage =
		stage == EmpiresVehicleStage::BUYING ||
		stage == EmpiresVehicleStage::ENTERING ||
		stage == EmpiresVehicleStage::DRIVING ||
		stage == EmpiresVehicleStage::STUN_EXIT ||
		stage == EmpiresVehicleStage::GIVE_UP_EXIT;
	if (stationaryOrSeatedStage && prevStage != stage)
	{
		haltEmpiresFootLocomotion("vehicle-stage");
		if (m_pButtons != nullptr)
			m_pButtons->letGo(IN_DUCK);
		m_iButtons &= ~IN_DUCK;
	}
}

// Walking to the factory/buy spot: drop the running goal-roam. Its
// schedule kept moving the bot to a resource point while GOTO_FACTORY only
// asks for a route once the schedule is empty (run 135102: stage-timeout
// after 40 s, goal-roam arrived 5000 away).
void CBotEmpires::takeEmpiresVehicleMovement(bool directorOrder)
{
	if (directorOrder)
	{
		m_commanderMove.failed = true; // the walk to the factory replaces the director order
		m_commanderMove.stuck = false;
	}
	if (m_navGoal.active)
		endEmpiresNavmeshGoal("drop", "vehicle-goto-factory", 0.0f);
	cancelNavigationAttempt("vehicle-goto-factory");
	if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
		m_pSchedules->freeMemory();
}

void CBotEmpires::tickEmpiresVehicle()
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::VehicleSteer);
	if (gpGlobals == nullptr || engine == nullptr || m_pEdict == nullptr || m_pEdict->IsFree())
		return;
	const float now = gpGlobals->curtime;
	EmpiresVehicleBrain& v = m_vehicle;
	v.forward = v.side = 0.0f;
	v.buttons = 0;

	if (!isAlive() || m_pPlayerInfo == nullptr || m_pPlayerInfo->IsDead())
	{
		if (v.stage != EmpiresVehicleStage::NONE)
			resetEmpiresVehicle("dead", 3.0f);
		return;
	}
	// An engineer with a build order who spawned in an APC seat must still get out (run
	// 20261121-135318: BE engineer userid=9 sat in APC 572 until its order stalled at 232/250).
	// The own bot commander's team-director order (push/hold/defense, TODO 5.8) does not block buying or
	// driving: the order ends here locally and the commander drops it once the bot has no role any more
	// (crossroads dev_check pad 20261121-153156: the buy waited 200 s for a push to a resource point).
	const bool directorOrder = isEmpiresCommanderMoveActive() &&
		EmpiresCommanderOrderIsOurs(getTeam(), engine->IndexOfEdict(m_pEdict));
	if (directorOrder && v.stage != EmpiresVehicleStage::NONE)
	{
		RCBOT_DIAG("[RCBOT2] vehicle director-order-dropped userid=%d stage=%s\n", engine->GetPlayerUserId(m_pEdict),
			StageName(v.stage));
		m_commanderMove.failed = true;
		m_commanderMove.stuck = false;
		// The dropped order's route and schedule must not keep steering the buyer/driver away.
		cancelNavigationAttempt("vehicle-director-drop");
		if (m_pSchedules != nullptr)
			m_pSchedules->freeMemory();
		if (m_pNavigator != nullptr)
			m_pNavigator->clear();
	}
	const bool commanderMoveBlocks = isEmpiresCommanderMoveActive() && !directorOrder;
	const bool buildAssignPassengerExit = m_buildAssign.stage > 0 && !commanderVehicleEntryActive() &&
		!commanderMoveBlocks &&
		((v.stage == EmpiresVehicleStage::NONE && EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0) ||
		 (v.stage == EmpiresVehicleStage::GIVE_UP_EXIT && v.passengerExit));
	if (!buildAssignPassengerExit && (commanderVehicleEntryActive() || m_buildAssign.stage > 0 ||
		commanderMoveBlocks))
	{
		if (v.stage != EmpiresVehicleStage::NONE &&
			v.stage != EmpiresVehicleStage::DRIVING)
			resetEmpiresVehicle("other-owner", 5.0f);
		if (v.stage == EmpiresVehicleStage::NONE)
			return;
	}

	const int userId = engine->GetPlayerUserId(m_pEdict);
	const int client = engine->IndexOfEdict(m_pEdict);
	const int team = getTeam();
	const int enemyTeam = team == 2 ? 3 : 2;
	const int inVehicle = EmpiresVehiclePlayerVehicle(this, m_pEdict);

	if (v.bailLogStep > 0 && now >= v.bailLogAt && isAlive())
	{
		const Vector at = getOrigin();
		RCBOT_DIAG("[RCBOT2] vehicle bail-exit userid=%d step=%d pos=(%.0f %.0f %.0f) ground=%d\n", userId, v.bailLogStep, at.x,
			at.y, at.z, GroundAt(at, at.z) ? 1 : 0);
		v.bailLogStep = v.bailLogStep >= 4 ? 0 : v.bailLogStep + 1;
		v.bailLogAt = now + (v.bailLogStep == 2 ? 0.7f : 1.0f);
	}

	if (g_exitBlockUserId >= 0 && inVehicle >= 0 && v.stage == EmpiresVehicleStage::DRIVING &&
		inVehicle == v.vehicleIndex && v.vehicle != nullptr &&
		(g_exitBlockUserId == userId ||
		 (g_exitBlockUserId == 0 && (EmpiresVehicleReadInt(this, v.vehicle, "m_iChassis", -1) == 1 ||
			 EmpiresVehicleReadInt(this, v.vehicle, "m_iChassis", -1) == 9))))
	{
		g_exitBlockUserId = -1;
		edict_t* boxed = engine->PEntityOfEntIndex(inVehicle);
		const int props = ExitBlockSurround(boxed);
		const Vector at = boxed != nullptr ? CBotGlobals::entityOrigin(boxed) : Vector(0, 0, 0);
		// Passenger test: one teammate bot on foot (engineer first, never the commander)
		// respawns, so it lands in the boxed APC's passenger seat.
		int respawned = -1;
		if (g_exitBlockPassenger)
		{
			int fallback = -1;
			for (int i = 1; gpGlobals != nullptr && i <= gpGlobals->maxClients && respawned < 0; ++i)
			{
				edict_t* p = engine->PEntityOfEntIndex(i);
				CBot* bot = p != nullptr && !p->IsFree() && p != m_pEdict ? CBots::getBotPointer(p) : nullptr;
				bool commander = false;
				if (bot == nullptr || CClassInterface::getTeam(p) != team || EmpiresVehiclePlayerVehicle(this, p) >= 0 ||
					(CEmpiresMod::readCommanderFlag(p, commander) && commander))
					continue;
				if (static_cast<CBotEmpires*>(bot)->isEmpiresEngineerClass())
					respawned = i;
				else if (fallback < 0)
					fallback = i;
			}
			if (respawned < 0)
				respawned = fallback;
			if (respawned > 0)
			{
				g_exitBlockSpawnUserId = engine->GetPlayerUserId(engine->PEntityOfEntIndex(respawned));
				helpers->ClientCommand(engine->PEntityOfEntIndex(respawned), "kill\n");
			}
		}
		RCBOT_DIAG("[RCBOT2] vehicle exit-block placed userid=%d vehicle=%d chassis=%d props=%d respawn_userid=%d at=(%.0f %.0f %.0f)\n",
			userId, inVehicle, EmpiresVehicleReadInt(this, boxed, "m_iChassis", -1), props,
			respawned > 0 ? engine->GetPlayerUserId(engine->PEntityOfEntIndex(respawned)) : -1, at.x, at.y, at.z);
		if (!g_exitBlockPassenger)
		{
			v.nextAction = now;
			setEmpiresVehicleStage(EmpiresVehicleStage::GIVE_UP_EXIT, 10.0f);
			return;
		}
	}

	EmpiresVehicleTickContext ctx(v, now, directorOrder, userId, client, team, enemyTeam, inVehicle);

	// Phase 1a: decide (NONE), walk check, stage timeout, GOTO_FACTORY, BUYING, WAIT_SPAWN, APPROACH/ENTERING.
	if (tickEmpiresVehicleAcquire(ctx))
		return;
	// Phase 5a: GIVE_UP_EXIT, STUN_EXIT, STUN_THROW.
	if (tickEmpiresVehicleExitStages(ctx))
		return;
	// Phase 4a: REPAIR_ASSIST (engineer on foot repairing own/buddy vehicle).
	if (tickEmpiresVehicleRepairAssist(ctx))
		return;

	// Phase 2a: DRIVING preamble, kinematics, water depth, human handover & obstacle test.
	if (!tickEmpiresVehicleDrivingInit(ctx))
		return;
	const DriveWaterDepthScope waterScope(ctx.waterDepthScopeValue);

	// Phase 3a: cannon pivot, target choice & validation.
	tickEmpiresVehicleCombatTarget(ctx);

	// Phase 2b: tactical driving goal selection (APC hold, Bill Nye, standoff, hold, escort, Lawliet).
	if (tickEmpiresVehicleDriveGoal(ctx))
		return;

	// Phase 4b: damage/armor assessment, repair-pad retreat & refit, base repair requests.
	tickEmpiresVehicleRepairRetreat(ctx);

	if (ctx.lawlietDrive)
	{
		v.fightMove = false;
		ctx.ram = false;
		ctx.driveTo = ctx.lawlietHold ? ctx.origin : ctx.lawlietDriveTo;
		ctx.arrive = ctx.lawlietArrive;
		ctx.throttle = ctx.lawlietThrottle;
	}
	if (v.commanderCV && ctx.target == nullptr)
		ctx.arrive = v.cvArrive;

	// Phase 1b: factory bay straight exit & repair-pad exit.
	if (tickEmpiresVehicleFactoryExit(ctx))
		return;

	// Phase 2c: turn-test, navmesh route planning/following & detours.
	if (tickEmpiresVehicleRoute(ctx))
		return;

	// Phase 2d: context steering, gates, edge avoidance, bail-out, maneuvers & throttle/braking.
	if (tickEmpiresVehicleSteering(ctx))
		return;

	// Phase 5b: driving stall detection, push-free, reverse & stall-escalate.
	if (tickEmpiresVehicleUnstickEscalate(ctx))
		return;

	// Phase 2e: wall brake, handbrake, cruise boost & CV boomtanking turn.
	tickEmpiresVehicleControls(ctx);

	// Phase 3b: turret aim, shell trace & weapon fire.
	tickEmpiresVehicleCombatFire(ctx);

	// Phase 5c: clip-ahead clamp, commit vehicle controls & periodic telemetry.
	tickEmpiresVehicleDrivingFinalize(ctx);
}

bool CBotEmpires::startEmpiresCommanderDrive(edict_t* cv, const Vector& goal)
{
	if (cv == nullptr || cv->IsFree() || engine == nullptr || gpGlobals == nullptr ||
		EmpiresVehiclePlayerVehicle(this, m_pEdict) != engine->IndexOfEdict(cv))
		return false;
	resetEmpiresVehicle("commander-drive", 0.0f);
	EmpiresVehicleBrain& v = m_vehicle;
	v.vehicle = cv;
	v.vehicleIndex = engine->IndexOfEdict(cv);
	v.commanderCV = true;
	v.cvGoal = goal;
	v.lastVehicleOrigin = CBotGlobals::entityOrigin(cv);
	v.lastSampleTime = gpGlobals->curtime;
	v.stage = EmpiresVehicleStage::DRIVING;
	RCBOT_DIAG("[RCBOT2] cv-drive start userid=%d cv=%d from=(%.0f %.0f %.0f) goal=(%.0f %.0f %.0f) tick=%d\n",
		engine->GetPlayerUserId(m_pEdict), v.vehicleIndex, v.lastVehicleOrigin.x, v.lastVehicleOrigin.y,
		v.lastVehicleOrigin.z, goal.x, goal.y, goal.z, gpGlobals->tickcount);
	return true;
}

namespace
{
struct WreckClaim
{
	int engineerUserId = -1;
	float until = 0.0f;
};
WreckClaim s_wreckClaim[MAX_EDICTS];

bool FactoryBuildAttachmentPos(edict_t* factory, Vector& build)
{
	if (factory == nullptr || factory->IsFree() || factory->GetCollideable() == nullptr)
		return false;
	const bool nf = CClassInterface::getTeam(factory) == 2;
	matrix3x4_t toWorld;
	AngleMatrix(factory->GetCollideable()->GetCollisionAngles(), factory->GetCollideable()->GetCollisionOrigin(), toWorld);
	VectorTransform(nf ? Vector(172.5f, 0.0f, 172.5f) : Vector(0.0f, 0.0f, 200.0f), toWorld, build);
	return true;
}
} // namespace

void CBotEmpires::abortEmpiresWreckAndWallDeconstruct(const char* reason)
{
	// Strictly idempotent fast-path: safe to invoke every ~33 Hz tick while a strict human
	// commander order is active without emitting logs, resetting timers, or switching weapons.
	const bool wreckActive = m_wreckClear.target != 0 || m_wreckClear.attacking;
	const bool wallActive = m_wallDeconstruct.target.get() != nullptr || m_wallDeconstruct.attacking;
	if (!wreckActive && !wallActive)
		return;

	const char* why = (reason != nullptr && reason[0] != '\0') ? reason : "preempted";
	const int userId = (engine != nullptr && m_pEdict != nullptr && !m_pEdict->IsFree())
		? engine->GetPlayerUserId(m_pEdict) : -1;
	if (wreckActive)
	{
		RCBOT_DIAG("[RCBOT2] wreck-clear end userid=%d veh=%d bay=%d reason=preempted-%s hp=%d\n",
			userId, m_wreckClear.target, m_wreckClear.bay ? 1 : 0, why, m_wreckClear.lastHp);
		if (m_wreckClear.attacking && m_pButtons != nullptr)
			m_pButtons->letGo(IN_ATTACK);
		m_wreckClear.target = 0;
		m_wreckClear.lastHp = -1;
		m_wreckClear.bay = false;
		m_wreckClear.attacking = false;
		m_wreckClear.progressLogged = false;
	}
	if (wallActive)
	{
		RCBOT_DIAG("[RCBOT2] wall-breach deconstruct-abort userid=%d reason=preempted-%s\n", userId, why);
		if (m_wallDeconstruct.attacking && m_pButtons != nullptr)
			m_pButtons->letGo(IN_ATTACK);
		m_wallDeconstruct.target = nullptr;
		m_wallDeconstruct.attacking = false;
	}
}

// 5.8a / 3.17: Engineers deconstruct destroyed vehicle carcasses (m_iCarcassHealth > 0, !alive)
// blocking an own vehicle factory bay or sitting in base, using the Engineer kit PrimaryAttack
// (server_srv.so 0x3d0d61..0x3d1096 removes the carcass and refunds resources for any team's wreck).
bool CBotEmpires::handleEmpiresWreckDeconstruct()
{
	m_wreckClear.attacking = false;
	if (gpGlobals == nullptr || engine == nullptr || !isEmpiresEngineerClass() ||
		m_revive.target != 0 || m_heal.target != 0 || m_buildAssign.stage > 0 || m_ammoCrate.stage != 0 ||
		m_deploy.stage >= 2 || m_turretBuild.refinery != 0 || m_turretBuild.building != 0 ||
		m_turretBuild.armed || m_turretBuild.upgrade != 0 || commanderDutyBlocksSideTasks() ||
		m_vehicle.stage != EmpiresVehicleStage::NONE)
	{
		m_wreckClear.target = 0;
		return false;
	}
	const float now = gpGlobals->curtime;
	const int team = getTeam();
	const int userId = engine->GetPlayerUserId(m_pEdict);
	if (team != 2 && team != 3)
		return false;

	auto stopWreck = [&](const char* reason, float cooldown)
	{
		if (m_wreckClear.target > 0 && m_wreckClear.target < MAX_EDICTS)
			s_wreckClaim[m_wreckClear.target] = {userId, now + cooldown};
		RCBOT_DIAG("[RCBOT2] wreck-clear end userid=%d veh=%d bay=%d reason=%s hp=%d\n",
			userId, m_wreckClear.target, m_wreckClear.bay ? 1 : 0, reason, m_wreckClear.lastHp);
		m_wreckClear.target = 0;
		m_wreckClear.lastHp = -1;
		m_wreckClear.bay = false;
		m_wreckClear.attacking = false;
		m_wreckClear.progressLogged = false;
		m_wreckClear.nextSearch = now + 2.0f;
		cancelNavigationAttempt("wreck-clear-end");
		setLookAtTask(LOOK_NONE);
		return false;
	};

	if (m_wreckClear.target == 0)
	{
		if (now < m_wreckClear.nextSearch)
			return false;
		m_wreckClear.nextSearch = now + 2.0f;

		edict_t* factory = nullptr;
		Vector factoryOrigin, factoryBuild;
		int factoryTeam = -1;
		const bool hasFactory = findEmpiresVehicleFactory(team, factory, factoryOrigin, factoryTeam) &&
			FactoryBuildAttachmentPos(factory, factoryBuild);

		const char* cvClass = team == 2 ? "emp_nf_commander" : "emp_imp_commander";
		Vector cvPos;
		bool hasCV = false;
		int bestIdx = 0;
		int bestHp = 0;
		bool bestBay = false;
		float bestScore = 1.0e9f;
		float bestDist = 0.0f;
		// Wave 8: Explicit human Commander / SL order on or beside a vehicle carcass always recycles it.
		{
			int hType = 0, hEnt = 0;
			Vector hPos = vec3_origin;
			if (hasActiveHumanCommanderOrder(&hType, &hEnt, &hPos))
			{
				if (hType == EmpiresPriority::kOrderAttackTarget && hEnt > 0 && hEnt < MAX_EDICTS)
				{
					edict_t* e = engine->PEntityOfEntIndex(hEnt);
					int cHp = 0;
					if (IsClass(e, "emp_vehicle") && !EmpiresVehicleAlive(this, e) &&
						readEmpiresEntityIntProperty(e, "m_iCarcassHealth", cHp) && cHp > 0)
					{
						bestIdx = hEnt;
						bestHp = cHp;
						bestBay = false;
						bestDist = Dist2D(getOrigin(), CBotGlobals::entityOrigin(e));
						bestScore = -20000.0f;
					}
				}
				else if (hPos.IsValid() && hPos.LengthSqr() > 1.0f)
				{
					for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
					{
						edict_t* e = engine->PEntityOfEntIndex(i);
						int cHp = 0;
						if (!IsClass(e, "emp_vehicle") || EmpiresVehicleAlive(this, e) ||
							!readEmpiresEntityIntProperty(e, "m_iCarcassHealth", cHp) || cHp <= 0)
							continue;
						if (Dist2D(CBotGlobals::entityOrigin(e), hPos) <= 280.0f)
						{
							bestIdx = i;
							bestHp = cHp;
							bestBay = false;
							bestDist = Dist2D(getOrigin(), CBotGlobals::entityOrigin(e));
							bestScore = -20000.0f;
							break;
						}
					}
				}
			}
		}
		if (bestIdx == 0 && rcbot_empires_world_snapshot_cache.GetBool())
		{
			const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
			for (const EmpiresSnapshotVehicle& sv : snap.vehicles)
			{
				if (!hasCV && std::strcmp(sv.className, cvClass) == 0)
				{
					cvPos = sv.origin;
					hasCV = true;
				}
			}
			for (const EmpiresSnapshotVehicle& sv : snap.vehicles)
			{
				if (std::strcmp(sv.className, "emp_vehicle") != 0 || sv.alive || sv.carcassHealth <= 0)
					continue;
				if (sv.entIndex > 0 && sv.entIndex < MAX_EDICTS && now < s_wreckClaim[sv.entIndex].until)
					continue;
				if (EmpiresIsEngibot(m_pEdict) && !EmpiresEngibotWithinLeash(m_pEdict, sv.origin))
					continue;
				const float distToEng = Dist2D(getOrigin(), sv.origin);
				const float distToBuild = hasFactory ? Dist2D(sv.origin, factoryBuild) : 1.0e9f;
				const float distToCV = hasCV ? Dist2D(sv.origin, cvPos) : 1.0e9f;
				const EmpiresWreckClear::CarcassEval ev = EmpiresWreckClear::EvaluateCarcass(
					sv.alive, sv.carcassHealth, distToEng, hasFactory, distToBuild, hasCV, distToCV);
				if (!ev.eligible || ev.score >= bestScore)
					continue;
				bestScore = ev.score;
				bestIdx = sv.entIndex;
				bestHp = sv.carcassHealth;
				bestBay = ev.blocksFactory;
				bestDist = distToEng;
			}
		}
		else
		{
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && !hasCV; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				if (IsClass(e, cvClass))
				{
					cvPos = CBotGlobals::entityOrigin(e);
					hasCV = true;
				}
			}
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				if (!IsClass(e, "emp_vehicle"))
					continue;
				if (now < s_wreckClaim[i].until)
					continue;
				const bool alive = EmpiresVehicleAlive(this, e);
				int carcassHp = 0;
				if (alive || !readEmpiresEntityIntProperty(e, "m_iCarcassHealth", carcassHp) || carcassHp <= 0)
					continue;
				const Vector at = CBotGlobals::entityOrigin(e);
				if (EmpiresIsEngibot(m_pEdict) && !EmpiresEngibotWithinLeash(m_pEdict, at))
					continue;
				const float distToEng = Dist2D(getOrigin(), at);
				const float distToBuild = hasFactory ? Dist2D(at, factoryBuild) : 1.0e9f;
				const float distToCV = hasCV ? Dist2D(at, cvPos) : 1.0e9f;
				const EmpiresWreckClear::CarcassEval ev = EmpiresWreckClear::EvaluateCarcass(
					alive, carcassHp, distToEng, hasFactory, distToBuild, hasCV, distToCV);
				if (!ev.eligible || ev.score >= bestScore)
					continue;
				bestScore = ev.score;
				bestIdx = i;
				bestHp = carcassHp;
				bestBay = ev.blocksFactory;
				bestDist = distToEng;
			}
		}
		if (bestIdx == 0)
			return false;
		releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::WRECK_DECONSTRUCT, "wreck-clear");
		m_wreckClear.target = bestIdx;
		m_wreckClear.lastHp = bestHp;
		m_wreckClear.bay = bestBay;
		m_wreckClear.progressLogged = false;
		m_wreckClear.nextNav = 0.0f;
		m_wreckClear.progressAt = now;
		m_wreckClear.bestDist = bestDist;
		s_wreckClaim[bestIdx] = {userId, now + 4.0f};
		RCBOT_DIAG("[RCBOT2] wreck-clear start userid=%d veh=%d bay=%d hp=%d dist=%.0f\n",
			userId, bestIdx, bestBay ? 1 : 0, bestHp, bestDist);
	}

	edict_t* carcass = m_wreckClear.target > 0 && m_wreckClear.target < MAX_EDICTS ?
		engine->PEntityOfEntIndex(m_wreckClear.target) : nullptr;
	int carcassHp = 0;
	if (!IsClass(carcass, "emp_vehicle") || EmpiresVehicleAlive(this, carcass) ||
		!readEmpiresEntityIntProperty(carcass, "m_iCarcassHealth", carcassHp) || carcassHp <= 0)
	{
		RCBOT_DIAG("[RCBOT2] wreck-clear done userid=%d veh=%d bay=%d reason=removed\n",
			userId, m_wreckClear.target, m_wreckClear.bay ? 1 : 0);
		if (m_wreckClear.target > 0 && m_wreckClear.target < MAX_EDICTS)
			s_wreckClaim[m_wreckClear.target] = WreckClaim();
		m_wreckClear.target = 0;
		m_wreckClear.lastHp = -1;
		m_wreckClear.bay = false;
		m_wreckClear.nextSearch = now + 2.0f;
		cancelNavigationAttempt("wreck-clear-done");
		setLookAtTask(LOOK_NONE);
		return false;
	}
	s_wreckClaim[m_wreckClear.target] = {userId, now + 4.0f};

	const Vector eye = getEyePosition();
	Vector kitAim = CBotGlobals::worldCenter(carcass);
	const bool haveKitAim = findEmpiresKitAim(carcass, eye, kitAim, false);
	const float reach = (NearestOnVehicle(carcass, eye) - eye).Length();
	if (!haveKitAim)
	{
		const float dist = Dist2D(getOrigin(), CBotGlobals::entityOrigin(carcass));
		if (dist < m_wreckClear.bestDist - 40.0f)
		{
			m_wreckClear.bestDist = dist;
			m_wreckClear.progressAt = now;
		}
		else if (now - m_wreckClear.progressAt > 15.0f)
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=wreck-clear stage=2 reason=walk-stuck userid=%d veh=%d dist=%.0f reach=%.0f\n",
				userId, m_wreckClear.target, dist, reach);
			return stopWreck("walk-stuck", 45.0f);
		}
		const bool idle = m_pSchedules == nullptr || m_pSchedules->isEmpty();
		if (now >= m_wreckClear.nextNav && (idle || now >= m_wreckClear.nextNav + 8.0f))
		{
			m_wreckClear.nextNav = now + 3.0f;
			Vector spot = NearestOnVehicle(carcass, getOrigin());
			Vector away = getOrigin() - spot;
			away.z = 0.0f;
			if (away.Length() > 1.0f)
				spot += away.Normalized() * 35.0f;
			Vector onMesh;
			if (RCBotNavMesh::IsLoaded() && RCBotNavMesh::ClosestPointOnMesh(spot, 160.0f, onMesh))
				spot = onMesh;
			if (m_navGoal.active)
				endEmpiresNavmeshGoal("drop", "wreck-clear", 0.0f);
			if (dist < 220.0f || !requestNavigation(spot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
				setMoveTo(spot);
		}
		if (dist < 220.0f)
		{
			Vector spot = NearestOnVehicle(carcass, getOrigin());
			Vector away = getOrigin() - spot;
			away.z = 0.0f;
			if (away.Length() > 1.0f)
				spot += away.Normalized() * 35.0f;
			setMoveTo(spot);
		}
		return true;
	}

	// Within kit reach: clear build item, select engineer kit, aim at verified MASK_SHOT hit on carcass.
	cancelNavigationAttempt("wreck-clear-work");
	if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
		m_pSchedules->freeMemory();
	stopMoving();

	const char* kit = team == 2 ? "weapon_emp_nf_engineer_kit" : "weapon_emp_imp_engineer_kit";
	const edict_t* curWep = CClassInterface::getCurrentWeapon(m_pEdict);
	const bool kitActive = curWep != nullptr && !curWep->IsFree() && curWep->GetClassName() != nullptr &&
		std::strcmp(curWep->GetClassName(), kit) == 0;
	if (!kitActive)
		selectWeaponName(kit);
	int buildItem = 0;
	if (readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerBuildItem", buildItem) && buildItem != 0 && helpers != nullptr)
		helpers->ClientCommand(m_pEdict, "engSelect 0\n");

	if (carcassHp < m_wreckClear.lastHp)
	{
		if (!m_wreckClear.progressLogged)
		{
			m_wreckClear.progressLogged = true;
			RCBOT_DIAG("[RCBOT2] wreck-clear progress userid=%d veh=%d hp=%d->%d\n",
				userId, m_wreckClear.target, m_wreckClear.lastHp, carcassHp);
		}
		m_wreckClear.lastHp = carcassHp;
		m_wreckClear.progressAt = now;
	}
	else if (now - m_wreckClear.progressAt > 10.0f)
	{
		RCBOT_DIAG("[RCBOT2] stall-escalate who=wreck-clear stage=2 reason=no-progress userid=%d veh=%d hp=%d reach=%.0f aim=%d kit=%d item=%d\n",
			userId, m_wreckClear.target, carcassHp, reach, haveKitAim ? 1 : 0, kitActive ? 1 : 0, buildItem);
		return stopWreck("no-progress", 45.0f);
	}

	setLookVector(kitAim);
	setLookAtTask(LOOK_VECTOR, 0.25f);
	if (kitActive && buildItem == 0 &&
		(!EmpiresIsEngibot(m_pEdict) ||
			EmpiresTeamDirector::EngibotBuildDutyActive(now, rcbot_empires_engibot_build_rate.GetFloat())))
	{
		if (m_skirmish.active || m_skirmish.phase != 0)
			releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::WRECK_DECONSTRUCT, "wreck-clear-attack");
		primaryAttack(true, 0.35f);
		m_wreckClear.attacking = true;
	}
	return true;
}

// 5.8a: If a live enemy vehicle is parked inside our own vehicle factory bay, send a nearby
// Grenadier toward the bay so handleEmpiresRocketVehicle gets sightline and destroys it.
bool CBotEmpires::handleEmpiresFactoryBayEnemy()
{
	if (gpGlobals == nullptr || engine == nullptr || m_vehicle.stage != EmpiresVehicleStage::NONE ||
		commanderDutyBlocksSideTasks())
		return false;
	int classId = -1;
	bool classDesired = false, classKnown = false;
	const char* prop = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired, classKnown, prop) || classId != EMP_CLASS_GRENADIER)
		return false;
	const int team = getTeam();
	if (team != 2 && team != 3)
		return false;

	edict_t* factory = nullptr;
	Vector factoryOrigin, factoryBuild;
	int factoryTeam = -1;
	if (!findEmpiresVehicleFactory(team, factory, factoryOrigin, factoryTeam) ||
		!FactoryBuildAttachmentPos(factory, factoryBuild))
		return false;

	edict_t* blocker = nullptr;
	float bestDist = 1.0e9f;
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		for (const EmpiresSnapshotVehicle& sv : GetEmpiresWorldSnapshot().vehicles)
		{
			if (std::strcmp(sv.className, "emp_vehicle") != 0)
				continue;
			const float distToBay = Dist2D(sv.origin, factoryBuild);
			const float distToMe = Dist2D(getOrigin(), sv.origin);
			if (!EmpiresWreckClear::IsEnemyFactoryBlocker(sv.alive, sv.team, team, true, distToBay, distToMe))
				continue;
			if (distToMe < bestDist)
			{
				bestDist = distToMe;
				blocker = sv.edict;
			}
		}
	}
	else for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (!IsClass(e, "emp_vehicle"))
			continue;
		const bool alive = EmpiresVehicleAlive(this, e);
		const int vehTeam = EmpiresVehicleReadInt(this, e, "m_iTeamNum", -1);
		const Vector at = CBotGlobals::entityOrigin(e);
		const float distToBay = Dist2D(at, factoryBuild);
		const float distToMe = Dist2D(getOrigin(), at);
		if (!EmpiresWreckClear::IsEnemyFactoryBlocker(alive, vehTeam, team, true, distToBay, distToMe))
			continue;
		if (distToMe < bestDist)
		{
			bestDist = distToMe;
			blocker = e;
		}
	}
	if (blocker == nullptr)
		return false;
	const float now = gpGlobals->curtime;
	if (now < m_wreckClear.bayEnemyNextNav)
		return true;
	m_wreckClear.bayEnemyNextNav = now + 4.0f;
	const Vector targetPos = CBotGlobals::entityOrigin(blocker);
	Vector stand = targetPos;
	Vector away = getOrigin() - targetPos;
	away.z = 0.0f;
	if (away.Length() > 1.0f)
		stand = targetPos + away.Normalized() * 500.0f;
	Vector onMesh;
	if (RCBotNavMesh::IsLoaded() && RCBotNavMesh::ClosestPointOnMesh(stand, 250.0f, onMesh))
		stand = onMesh;
	if (m_navGoal.active)
		endEmpiresNavmeshGoal("drop", "bay-enemy-clear", 0.0f);
	if (!requestNavigation(stand, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
		return false;
	RCBOT_DIAG("[RCBOT2] bay-enemy-clear userid=%d veh=%d dist=%.0f\n",
		engine->GetPlayerUserId(m_pEdict), engine->IndexOfEdict(blocker), bestDist);
	return true;
}

// player_say event entry (bot_events.cpp). A bot speaker counts only for the test command.
int s_testWagesSpeaker = -1;
void EmpiresHandleWagesChatEvent(edict_t* speaker, const char* text)
{
	const bool test = s_testWagesSpeaker >= 0 && engine->GetPlayerUserId(speaker) == s_testWagesSpeaker;
	if (test)
		s_testWagesSpeaker = -1;
	HandleWagesChat(speaker, text, test);
}

// Test only (rcbotd empires_test_wages <speaker userid> <wages>): gives every other bot of the
// speaker's team that much wages, then runs the chat handler as if the speaker wrote "wages".
int EmpiresTestWagesChat(int speakerUserId, float wages)
{
	if (!EmpiresBinaryOffsetsTrusted())
		return -1;
	edict_t* speaker = nullptr;
	for (int i = 1; i <= gpGlobals->maxClients && speaker == nullptr; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e != nullptr && !e->IsFree() && engine->GetPlayerUserId(e) == speakerUserId)
			speaker = e;
	}
	if (speaker == nullptr)
		return -1;
	int set = 0;
	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		CBot* bot = CBots::getBot(slot);
		edict_t* e = bot != nullptr && bot->inUse() ? bot->getEdict() : nullptr;
		if (e == nullptr || e == speaker || CClassInterface::getTeam(e) != CClassInterface::getTeam(speaker))
			continue;
		*reinterpret_cast<float*>(reinterpret_cast<char*>(e->GetUnknown()->GetBaseEntity()) + 0x12c8) = wages;
		e->m_fStateFlags |= FL_EDICT_CHANGED | FL_FULL_EDICT_CHANGED; // StateChanged() needs engine-only symbols
		++set;
	}
	// Through the real chat: the bot says it, the game fires player_say.
	s_testWagesSpeaker = speakerUserId;
	if (helpers != nullptr)
		helpers->ClientCommand(speaker, "say test wages please\n");
	return set;
}

// Test only (rcbotd empires_vehicle_scalehp <factor>): scales the health of
// every non-commander vehicle. Returns how many were changed.
int EmpiresVehicleDebugScaleHealth(float factor, const float* sideFactors)
{
	if (gpGlobals == nullptr || engine == nullptr)
		return 0;
	int changed = 0;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (!IsClass(e, "emp_vehicle"))
			continue;
		int* hp = VehicleHealthField(e);
		if (hp == nullptr || *hp <= 0)
			continue;
		const int before = *hp;
		*hp = (std::max)(1, static_cast<int>(before * factor));
		float total = -1.0f;
		ReadEntityFloat(e, "m_flTotalHealth", total);
		int armor[4] = {-1, -1, -1, -1};
		if (float* sides = VehicleArmorSides(e))
		{
			int* mirror = static_cast<int*>(EmpiresFindEntityPropPtr(e, "m_iArmorInches", 0x1004u));
			for (int k = 0; k < 4; ++k)
			{
				if (sideFactors != nullptr && sides[k] > 0.0f)
				{
					sides[k] = (std::max)(1.0f, std::floor(sides[k] * sideFactors[k]));
					if (mirror != nullptr)
						mirror[k] = static_cast<int>(sides[k]);
				}
				armor[k] = static_cast<int>(sides[k]);
			}
		}
		RCBOT_DIAG("[RCBOT2] vehicle debug-hp veh=%d health=%d->%d total=%.0f armor=%d/%d/%d/%d\n", i, before, *hp,
			total, armor[0], armor[1], armor[2], armor[3]);
		++changed;
	}
	return changed;
}

// Test only (rcbotd empires_vehicle_setammo <magazine> <reserve>): sets every weapon of every
// vehicle with a turret. The tank's own counters (+0x90c magazine, +0x92c reserve, 8 slots,
// CEmpTank::GiveAmmo 0x697ce0) are what the game uses; the turret arrays are its network copies.
int EmpiresVehicleDebugSetAmmo(int magazine, int reserve)
{
	if (gpGlobals == nullptr || engine == nullptr || !EmpiresBinaryOffsetsTrusted())
		return 0;
	int changed = 0;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (!IsClass(e, "emp_vehicle") || e->GetUnknown() == nullptr || e->GetUnknown()->GetBaseEntity() == nullptr)
			continue;
		const char* className = e->GetClassName();
		if (className != nullptr && std::strstr(className, "commander") != nullptr)
			continue;
		int turretIndex = -1;
		CBaseHandle* handle = nullptr;
		{
			IServerNetworkable* net = e->GetUnknown()->GetNetworkable();
			ServerClass* cls = net != nullptr ? net->GetServerClass() : nullptr;
			unsigned offset = 0;
			if (cls != nullptr && UTIL_FindSendPropInfo(cls, "m_hTurret", &offset) && offset > 0)
				handle = reinterpret_cast<CBaseHandle*>(reinterpret_cast<char*>(e->GetUnknown()->GetBaseEntity()) + offset);
		}
		if (handle != nullptr && handle->IsValid())
			turretIndex = handle->GetEntryIndex();
		edict_t* turret = turretIndex > 0 && turretIndex < gpGlobals->maxEntities ? engine->PEntityOfEntIndex(turretIndex) : nullptr;
		std::int32_t weapons[8], ammo[8], clips[8];
		if (turret == nullptr || !ReadTurretArray(turret, "m_iWeapon", weapons))
			continue;
		char* tank = reinterpret_cast<char*>(e->GetUnknown()->GetBaseEntity());
		for (int k = 0; k < 8; ++k)
		{
			const bool used = weapons[k] >= 0 && weapons[k] <= 42;
			ammo[k] = used ? magazine : 0;
			clips[k] = used ? reserve : 0;
			if (used)
			{
				reinterpret_cast<int*>(tank + 0x90c)[k] = magazine;
				reinterpret_cast<int*>(tank + 0x92c)[k] = reserve;
			}
		}
		if (!ReadTurretArray(turret, "m_iWeaponAmmo", ammo, true) || !ReadTurretArray(turret, "m_iWeaponClips", clips, true))
			continue;
		turret->m_fStateFlags |= FL_EDICT_CHANGED | FL_FULL_EDICT_CHANGED; // StateChanged() needs engine-only symbols
		RCBOT_DIAG("[RCBOT2] vehicle debug-ammo veh=%d turret=%d magazine=%d reserve=%d\n", i, turretIndex, magazine, reserve);
		++changed;
	}
	return changed;
}

// Test only (rcbotd empires_vehicle_crate <distance>): puts an emp_eng_crate of the vehicle's team
// <distance> units beside the first non-commander vehicle, on the navmesh (3.10b step 2).
extern IServerTools* servertools;
static int* DebugTeamField(edict_t* e)
{
	IServerNetworkable* net = e != nullptr && e->GetUnknown() != nullptr ? e->GetUnknown()->GetNetworkable() : nullptr;
	ServerClass* cls = net != nullptr ? net->GetServerClass() : nullptr;
	unsigned offset = 0;
	if (cls == nullptr || e->GetUnknown()->GetBaseEntity() == nullptr || !UTIL_FindSendPropInfo(cls, "m_iTeamNum", &offset) ||
		offset == 0)
		return nullptr;
	return reinterpret_cast<int*>(reinterpret_cast<char*>(e->GetUnknown()->GetBaseEntity()) + offset);
}

static int DebugReadTeam(edict_t* e)
{
	const int* field = DebugTeamField(e);
	return field != nullptr ? *field : -1;
}

int EmpiresVehicleDebugCrate(float distance)
{
	if (gpGlobals == nullptr || engine == nullptr || servertools == nullptr)
		return -1;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (!IsClass(e, "emp_vehicle"))
			continue;
		const char* className = e->GetClassName();
		if (className != nullptr && std::strstr(className, "commander") != nullptr)
			continue;
		const int team = DebugReadTeam(e);
		if (team != 2 && team != 3)
			continue;
		const Vector at = CBotGlobals::entityOrigin(e);
		Vector spot = at;
		// Behind the vehicle first: at yaw 0 the Crossroads NF tank drove past the crate within its
		// 1000-unit feed radius and was refilled before the ammo trip (dev_crate run 20261129-180616).
		float heading = 0.0f;
		if (e->GetCollideable() != nullptr)
			heading = NormalizeYaw(e->GetCollideable()->GetCollisionAngles().y + 90.0f); // models face local +Y
		for (int k = 0; k < 8; ++k)
		{
			const float yaw = heading + 180.0f + 45.0f * static_cast<float>((k + 1) / 2) * (k % 2 == 0 ? 1.0f : -1.0f);
			Vector tryAt = at + YawDir(yaw) * distance;
			Vector onMesh;
			if (RCBotNavMesh::ClosestPointOnMesh(tryAt, 300.0f, onMesh) && std::fabs(Dist2D(onMesh, at) - distance) < 300.0f)
			{
				spot = onMesh;
				break;
			}
		}
		CBaseEntity* crate = servertools->CreateEntityByName("emp_eng_crate");
		if (crate == nullptr)
			return -1;
		char buf[64];
		snprintf(buf, sizeof(buf), "%d", team);
		servertools->SetKeyValue(crate, "TeamNum", buf);
		servertools->SetKeyValue(crate, "origin", spot + Vector(0, 0, 16));
		servertools->DispatchSpawn(crate);
		edict_t* ce = nullptr;
		for (int k = gpGlobals->maxClients + 1; k < gpGlobals->maxEntities && ce == nullptr; ++k)
		{
			edict_t* c = engine->PEntityOfEntIndex(k);
			if (IsClass(c, "emp_eng_crate") && c->GetUnknown() != nullptr && c->GetUnknown()->GetBaseEntity() == crate)
				ce = c;
		}
		const int ci = ce != nullptr ? engine->IndexOfEdict(ce) : -1;
		// The TeamNum keyvalue does not reach it (run 234730: read 0); set the field directly.
		if (int* field = DebugTeamField(ce))
		{
			*field = team;
			ce->m_fStateFlags |= FL_EDICT_CHANGED | FL_FULL_EDICT_CHANGED;
		}
		RCBOT_DIAG("[RCBOT2] vehicle debug-crate veh=%d crate=%d team=%d readteam=%d at=(%.0f %.0f %.0f) dist=%.0f\n", i, ci, team,
			ce != nullptr ? DebugReadTeam(ce) : -1, spot.x, spot.y, spot.z, Dist2D(spot, at));
		return ci;
	}
	return -1;
}

bool EmpiresBotIsClearingWreck(const CBot* bot, const edict_t* vehicle)
{
	if (bot == nullptr || vehicle == nullptr || engine == nullptr ||
		CBotGlobals::getCurrentMod() == nullptr ||
		CBotGlobals::getCurrentMod()->getBotType() != BOTTYPE_EMPIRES)
		return false;
	const CBotEmpires* emp = static_cast<const CBotEmpires*>(bot);
	const int idx = engine->IndexOfEdict(const_cast<edict_t*>(vehicle));
	return idx > 0 && emp->getWreckClearTarget() == idx;
}

void EmpiresRecordHumanHorn(edict_t* driver)
{
	CBotEmpires::handleHumanHorn(driver);
}

void CBotEmpires::handleHumanHorn(edict_t* driver)
{
	if (!rcbot_empires_horn_boarding.GetBool() || driver == nullptr || driver->IsFree() ||
		engine == nullptr || gpGlobals == nullptr || playerinfomanager == nullptr)
		return;
	if (!EmpiresIsHuman(driver) || !CBotGlobals::entityIsAlive(driver))
		return;
	const int team = CClassInterface::getTeam(driver);
	if (team != 2 && team != 3)
		return;
	// Pick any live CBotEmpires on the server as SendProp handle/int reader first.
	CBotEmpires* propReader = nullptr;
	for (int slot = 0; slot < RCBOT_MAXPLAYERS && propReader == nullptr; ++slot)
	{
		CBot* b = CBots::getBot(slot);
		if (b != nullptr && b->inUse())
			propReader = static_cast<CBotEmpires*>(b);
	}
	if (propReader == nullptr)
		return;
	const int driverIdx = engine->IndexOfEdict(driver);
	const int driverUid = engine->GetPlayerUserId(driver);
	const int vehIdx = EmpiresVehiclePlayerVehicle(propReader, driver);
	if (vehIdx <= 0 || vehIdx >= gpGlobals->maxEntities)
		return;
	edict_t* veh = engine->PEntityOfEntIndex(vehIdx);
	if (veh == nullptr || veh->IsFree() || !IsClass(veh, "emp_vehicle"))
		return;
	if (EmpiresVehicleReadInt(propReader, veh, "m_iTeamNum", -1) != team)
		return;
	const int chassis = EmpiresVehicleReadInt(propReader, veh, "m_iChassis", -1);
	const int totalSeats = EmpiresHumanFeel::ChassisTotalSeats(chassis);
	if (IsCommanderChassis(chassis) || IsArtilleryChassis(chassis) || totalSeats <= 1)
		return;
	if (!EmpiresVehicleAlive(propReader, veh))
		return;

	int seat0 = -1;
	if (!propReader->readEmpiresEntityHandleProperty(veh, "m_hPassengers", 0, seat0) || seat0 != driverIdx)
		return;

	int freeSeats = 0;
	for (int s = 1; s < totalSeats; ++s)
	{
		int occ = -1;
		if (propReader->readEmpiresEntityHandleProperty(veh, "m_hPassengers", s, occ) && occ <= 0)
			++freeSeats;
	}
	if (freeSeats <= 0)
	{
		RCBOT_DIAG("[RCBOT2] horn-board skip driver=%d veh=%d chassis=%d reason=full\n",
			driverUid, vehIdx, chassis);
		return;
	}

	int driverSquad = 0;
	(void)propReader->readEmpiresEntityIntProperty(driver, "m_iSquad", driverSquad);
	const Vector vehOrigin = CBotGlobals::entityOrigin(veh);
	const float now = gpGlobals->curtime;

	int alreadyApproaching = 0;
	EmpiresHumanFeel::HornBoardCandidate cands[RCBOT_MAXPLAYERS];
	CBotEmpires* candBots[RCBOT_MAXPLAYERS] = {};
	int nCands = 0;

	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		CBot* raw = CBots::getBot(slot);
		if (raw == nullptr || !raw->inUse() || !raw->isAlive())
			continue;
		CBotEmpires* bot = static_cast<CBotEmpires*>(raw);
		edict_t* pe = bot->getEdict();
		if (pe == nullptr || pe->IsFree() || pe == driver ||
			bot->getTeam() != team || EmpiresIsEngibot(pe))
			continue;
		// Refresh bots already heading to this honking vehicle so repeated honks do not over-assign.
		if (bot->m_vehicle.hornRideAlong && bot->m_vehicle.vehicleIndex == vehIdx &&
			(bot->m_vehicle.stage == EmpiresVehicleStage::APPROACH ||
			 bot->m_vehicle.stage == EmpiresVehicleStage::ENTERING))
		{
			bot->m_vehicle.stageUntil = (std::max)(bot->m_vehicle.stageUntil,
				now + EmpiresHumanFeel::kHornBoardAssignSeconds);
			++alreadyApproaching;
			continue;
		}
		if (bot->empiresVehicleOwnsBot() || bot->commanderVehicleEntryActive() ||
			bot->m_buildAssign.stage > 0 || bot->m_revive.target > 0 ||
			bot->empiresVehicleRepairClaimed() || EmpiresVehiclePlayerVehicle(bot, pe) >= 0)
			continue;
		const int botIdx = engine->IndexOfEdict(pe);
		if (botIdx > 0 && EmpiresLawlietBlocksSideTasks(team, botIdx))
			continue;
		const float dist = Dist2D(bot->getOrigin(), vehOrigin);
		if (dist > EmpiresHumanFeel::kHornBoardMaxDist)
			continue;
		int botSquad = 0;
		(void)bot->readEmpiresEntityIntProperty(pe, "m_iSquad", botSquad);
		EmpiresHumanFeel::HornBoardCandidate c;
		c.botIndex = botIdx;
		c.userId = engine->GetPlayerUserId(pe);
		c.sameSquad = driverSquad > 0 && botSquad == driverSquad;
		c.dist2d = dist;
		cands[nCands] = c;
		candBots[nCands] = bot;
		++nCands;
	}

	const int slotsNeeded = freeSeats - alreadyApproaching;
	if (slotsNeeded <= 0)
		return;
	int picked[8] = {};
	const int nPicked = EmpiresHumanFeel::SelectHornBoarders(cands, nCands, slotsNeeded, picked, 8);
	for (int i = 0; i < nPicked; ++i)
	{
		const int ci = picked[i];
		CBotEmpires* bot = candBots[ci];
		EmpiresVehicleBrain& v = bot->m_vehicle;
		if (bot->m_navGoal.active)
			bot->endEmpiresNavmeshGoal("drop", "horn-board", 0.0f);
		bot->cancelNavigationAttempt("horn-board");
		if (bot->m_pSchedules != nullptr && !bot->m_pSchedules->isEmpty())
			bot->m_pSchedules->freeMemory();
		v.vehicle = veh;
		v.vehicleIndex = vehIdx;
		v.hornRideAlong = true;
		v.hornDriverUserId = driverUid;
		v.hornStationarySince = 0.0f;
		v.hornRouteGoal = Vector(0.0f, 0.0f, 0.0f);
		v.billNye = false;
		v.passengerExit = false;
		v.stage = EmpiresVehicleStage::APPROACH;
		v.stageSince = now;
		v.stageUntil = now + EmpiresHumanFeel::kHornBoardAssignSeconds;
		v.nextAction = now;
		RCBOT_DIAG("[RCBOT2] horn-board assign userid=%d driver=%d veh=%d chassis=%d squad=%d same_squad=%d dist=%.0f free_seats=%d\n",
			cands[ci].userId, driverUid, vehIdx, chassis, driverSquad,
			cands[ci].sameSquad ? 1 : 0, cands[ci].dist2d, freeSeats);
	}
}

void EmpiresVehicleLevelReset()
{
	for (int& bought : s_teamVehiclesBought)
		bought = 0;
	EmpiresTeamEconomy::ResetOpeningJeepReservations();
	for (VehicleHandoverRecord& hr : s_vehicleHandover)
		hr = VehicleHandoverRecord();
	for (auto& teamArr : s_chassisPrivilegeBlockedUntil)
		for (float& t : teamArr)
			t = 0.0f;
	for (RepairRequest& r : s_repairRequest)
		r = RepairRequest();
	for (WreckClaim& c : s_wreckClaim)
		c = WreckClaim();
	for (auto& team : s_ammoRequest)
		for (EmpiresAmmoRequest& r : team)
			r = EmpiresAmmoRequest();
	EmpiresAmmoResupplyLevelReset();
	g_waitSpotRegistry.Clear();
	g_flagCapRegistry.Clear();
	g_vehicleUnreachableGoals.Reset();
	g_vehicleQuarantine.Clear();
	for (VehicleEmptyTrack& tr : g_vehicleEmpty)
		tr = VehicleEmptyTrack();
	for (BotAbandonRecord& ab : g_botAbandon)
		ab = BotAbandonRecord();
	g_pushZones.clear();
	g_pushZonesAt = -1.0f;
	g_obstacleTest = VehicleObstacleTest();
	g_maneuverPerf = ManeuverPerf();
	g_maneuverTick = -1;
	g_maneuverTickCalls = 0;
	for (auto& c : s_kitAimCache)
		c = EmpiresPerf::RepairAimCacheEntry();
	for (auto& c : s_realSurfaceCache)
		c = EmpiresPerf::RepairAimCacheEntry();
}

const EmpiresVehicleQuarantine::QuarantinedVehicleRegistry& EmpiresGetVehicleQuarantineRegistry()
{
	return EmpiresVehicleInternal::g_vehicleQuarantine;
}

EmpiresVehicleQuarantine::EncounterAction CBotEmpires::evaluateFriendlyVehicleEncounter(
	const EmpiresVehicleTickContext& ctx, const bool stuckFrontPeer,
	int* outPeerIndex, float* outNearestAhead, float* outNearestAheadSpeed)
{
	using namespace EmpiresVehicleInternal;
	if (outPeerIndex != nullptr)
		*outPeerIndex = -1;
	if (outNearestAhead != nullptr)
		*outNearestAhead = 1.0e9f;
	if (outNearestAheadSpeed != nullptr)
		*outNearestAheadSpeed = 0.0f;

	EmpiresVehicleBrain& v = ctx.v;
	const Vector fwdDir = YawDir(ctx.heading);
	const Vector leftDir(-fwdDir.y, fwdDir.x, 0.0f);

	edict_t* ownVf = nullptr;
	Vector ownVfOrigin;
	int ownVfTeam = -1;
	const bool haveOwnVf = findEmpiresVehicleFactory(ctx.team, ownVf, ownVfOrigin, ownVfTeam);
	const bool selfInVfOrPadExit = v.exitUntil > 0.0f || v.padExitUntil > 0.0f ||
		(haveOwnVf && IsNearFactoryBay(ownVf, ctx.origin, 450.0f));
	const float selfGateDist = v.ctxNarrow ? Dist2D(ctx.origin, v.ctxGatePoint) : 9999.0f;

	int bestPeerIdx = -1;
	edict_t* bestPeer = nullptr;
	float bestScore = 1.0e9f;
	float bestDist = 9999.0f;
	float bestFwdDot = 0.0f;
	float bestAlignDot = 0.0f;
	float bestLateral = 0.0f;
	float bestOtherSpeed = 0.0f;
	bool bestHasDriver = false;
	bool bestIsHuman = false;
	bool bestIsCv = false;
	bool bestOtherExiting = false;
	int bestOtherChassis = 0;
	bool bestOtherCombat = false;
	bool bestOtherReversing = false;
	bool bestOtherParked = false;
	bool bestSelfGateThroatAdvantage = false;

	int nearestAheadIdx = -1;
	const float scanMaxDist = stuckFrontPeer ? 360.0f : 520.0f;
	for (int oi = gpGlobals->maxClients + 1; oi < gpGlobals->maxEntities; ++oi)
	{
		if (oi == v.vehicleIndex)
			continue;
		edict_t* oe = engine->PEntityOfEntIndex(oi);
		if (!IsClass(oe, "emp_vehicle") ||
			EmpiresVehicleReadInt(this, oe, "m_iTeamNum", -1) != ctx.team ||
			!EmpiresVehicleAlive(this, oe))
			continue;
		const Vector oOrigin = CBotGlobals::entityOrigin(oe);
		Vector rel = oOrigin - ctx.origin;
		rel.z = 0.0f;
		const float d = rel.Length2D();
		if (d < 1.0f || d >= scanMaxDist)
			continue;
		const float fwdDot = (rel.x * fwdDir.x + rel.y * fwdDir.y) / d;
		if (fwdDot > 0.85f && outNearestAhead != nullptr && d < *outNearestAhead)
		{
			*outNearestAhead = d;
			nearestAheadIdx = oi;
			if (outNearestAheadSpeed != nullptr)
				*outNearestAheadSpeed = 0.0f;
		}
		const float minDot = stuckFrontPeer ? 0.35f : 0.45f;
		if (fwdDot < minDot)
			continue;

		int oDriverIdx = -1;
		const bool readDrv = readEmpiresEntityHandleProperty(oe, "m_hPassengers", 0, oDriverIdx);
		edict_t* oDrvEdict = (readDrv && oDriverIdx >= 1 && oDriverIdx <= gpGlobals->maxClients)
			? engine->PEntityOfEntIndex(oDriverIdx) : nullptr;
		const bool oHasDriver = oDrvEdict != nullptr && !oDrvEdict->IsFree();
		if (!oHasDriver)
			continue;

		const CBotEmpires* otherBot = static_cast<const CBotEmpires*>(CBots::getBotPointer(oDrvEdict));
		bool oIsHuman = false;
		if (otherBot == nullptr && playerinfomanager != nullptr)
		{
			IPlayerInfo* pInfo = playerinfomanager->GetPlayerInfo(oDrvEdict);
			oIsHuman = pInfo == nullptr || !pInfo->IsFakeClient();
		}

		Vector oVel(0, 0, 0);
		CClassInterface::getVelocity(oe, &oVel);
		if (rcbot_empires_vehicle_control_v2.GetBool() && oVel.Length2D() < 1.0f && otherBot != nullptr)
			oVel = otherBot->m_vehicle.velocity;
		const float oSpeed = oVel.Length2D();
		if (oi == nearestAheadIdx && outNearestAheadSpeed != nullptr)
			*outNearestAheadSpeed = (std::max)(0.0f, oVel.x * fwdDir.x + oVel.y * fwdDir.y);
		QAngle oAng(0, 0, 0);
		if (oe->GetCollideable() != nullptr)
			oAng = oe->GetCollideable()->GetCollisionAngles();
		const Vector oFwd = YawDir(NormalizeYaw(oAng.y + 90.0f));
		const float alignDot = oFwd.x * fwdDir.x + oFwd.y * fwdDir.y;
		const float oFwdSpeed = oVel.x * oFwd.x + oVel.y * oFwd.y;
		const int oChassis = EmpiresVehicleReadInt(this, oe, "m_iChassis", 0);
		const bool oIsCv = IsCommanderChassis(oChassis);

		bool oReversing = oFwdSpeed < -35.0f;
		bool oParked = false;
		bool oExiting = haveOwnVf && IsNearFactoryBay(ownVf, oOrigin, 450.0f);
		bool oCombat = !oIsCv;
		bool selfThroatAdv = false;
		if (otherBot != nullptr)
		{
			const EmpiresVehicleBrain& ov = otherBot->m_vehicle;
			oReversing = oReversing || ctx.now < ov.reverseUntil || ov.cvBackUntil > 0.0f ||
				ov.retreatCorridor.active ||
				(ov.kTurn.active && ov.kTurn.leg == EmpiresVehicleKTurn::Leg::REVERSE_ARC) ||
				(ov.localEscape.active && ov.localEscape.stepIndex == 0 && ov.localEscape.plan.forwardDir < 0.0f);
			oParked = ov.parkValid || ov.cvArrived;
			oExiting = oExiting || ov.exitUntil > 0.0f || ov.padExitUntil > 0.0f;
			oCombat = !ov.retreating && (ov.goalValid || ov.goalKind == 0 || ov.goalKind == 3 || ov.goalKind == 4);
			const float oGateDist = ov.ctxNarrow ? Dist2D(oOrigin, ov.ctxGatePoint) : 9999.0f;
			if (selfGateDist < 240.0f && oGateDist >= 280.0f)
				selfThroatAdv = true;
			else if (oGateDist < 240.0f && selfGateDist >= 280.0f)
				oExiting = true;
		}
		else if (selfGateDist < 240.0f && v.ctxNarrow && Dist2D(oOrigin, v.ctxGatePoint) >= 280.0f)
		{
			selfThroatAdv = true;
		}

		const float score = (oi == v.encounterYield.peerVehicle && ctx.now < v.encounterYield.latchUntil)
			? (d * 0.5f) : d;
		if (score < bestScore)
		{
			bestScore = score;
			bestPeerIdx = oi;
			bestPeer = oe;
			bestDist = d;
			bestFwdDot = fwdDot;
			bestAlignDot = alignDot;
			bestLateral = rel.x * leftDir.x + rel.y * leftDir.y;
			bestOtherSpeed = oSpeed;
			bestHasDriver = oHasDriver;
			bestIsHuman = oIsHuman;
			bestIsCv = oIsCv;
			bestOtherExiting = oExiting;
			bestOtherChassis = oChassis;
			bestOtherCombat = oCombat;
			bestOtherReversing = oReversing;
			bestOtherParked = oParked;
			bestSelfGateThroatAdvantage = selfThroatAdv;
		}
	}

	EmpiresVehicleQuarantine::EncounterEvalInput in;
	in.now = ctx.now;
	in.maxMove = kMaxMove;
	in.forwardSpeed = ctx.forwardSpeed;
	in.self.vehicleIndex = v.vehicleIndex;
	in.self.hasDriver = true;
	in.self.isHumanDriver = false;
	in.self.isCommanderCV = v.commanderCV || IsCommanderChassis(ctx.chassis);
	in.self.exitingFactoryOrGateThroat = selfInVfOrPadExit || bestSelfGateThroatAdvantage;
	in.self.chassis = ctx.chassis;
	in.self.hasCombatAssignment = !v.retreating && (v.goalValid || v.goalKind == 0 || v.goalKind == 3 || v.goalKind == 4);
	in.hasPeer = (bestPeer != nullptr);
	in.stuckFrontPeer = stuckFrontPeer && (bestPeer != nullptr);
	in.atPassageNow = ctx.atPassageNow;
	in.rearSafe = ctx.rearSafe;
	in.selfLeftClear = ctx.sideClearLeft;
	in.selfRightClear = ctx.sideClearRight;
	if (bestPeer != nullptr)
	{
		in.other.vehicleIndex = bestPeerIdx;
		in.other.hasDriver = bestHasDriver;
		in.other.isHumanDriver = bestIsHuman;
		in.other.isCommanderCV = bestIsCv;
		in.other.exitingFactoryOrGateThroat = bestOtherExiting;
		in.other.chassis = bestOtherChassis;
		in.other.hasCombatAssignment = bestOtherCombat;
		in.dist = bestDist;
		in.fwdDot = bestFwdDot;
		in.headingAlignDot = bestAlignDot;
		in.otherSpeed = bestOtherSpeed;
		in.otherReversing = bestOtherReversing;
		in.otherParkedOrHeld = bestOtherParked;
		in.peerLateralOffset = bestLateral;
		if (outPeerIndex != nullptr)
			*outPeerIndex = bestPeerIdx;
	}
	return EmpiresVehicleQuarantine::EvaluateVehicleEncounter(v.encounterYield, in);
}

void EmpiresRefreshVehicleQuarantineLive(const float now)
{
	if (engine == nullptr || gpGlobals == nullptr)
		return;
	auto& reg = EmpiresVehicleInternal::g_vehicleQuarantine;
	reg.PruneExpired(now);
	for (std::size_t i = 0; i < EmpiresVehicleQuarantine::kMaxQuarantinedVehicles; ++i)
	{
		const EmpiresVehicleQuarantine::QuarantineEntry e = reg.entries[i];
		if (!e.active)
			continue;
		if (e.entIndex <= gpGlobals->maxClients || e.entIndex >= gpGlobals->maxEntities)
		{
			reg.Invalidate(e.entIndex);
			continue;
		}
		edict_t* ed = engine->PEntityOfEntIndex(e.entIndex);
		const bool validVeh = ed != nullptr && !ed->IsFree() && ed->GetClassName() != nullptr &&
			std::strcmp(ed->GetClassName(), "emp_vehicle") == 0 && EmpiresVehicleAlive(nullptr, ed);
		const int serial = validVeh ? ed->m_NetworkSerialNumber : -1;
		const Vector pos = validVeh ? CBotGlobals::entityOrigin(ed) : Vector(0, 0, 0);
		reg.ObserveLiveVehicle(e.entIndex, serial, validVeh, pos.x, pos.y, now);
	}
}

// Test-only: arm an obstacle for the next NF Light/BE AFV driver (see VehicleObstacleTest).
bool EmpiresVehicleDebugObstacle(float ahead, float lateral, float entrySpeed, const char* model)
{
	if (servertools == nullptr || enginetrace == nullptr)
		return false;
	g_obstacleTest = VehicleObstacleTest();
	g_obstacleTest.armed = true;
	g_obstacleTest.ahead = (std::max)(300.0f, ahead);
	g_obstacleTest.lateral = lateral;
	g_obstacleTest.entrySpeed = entrySpeed;
	if (model != nullptr && *model != '\0')
		snprintf(g_obstacleTest.model, sizeof(g_obstacleTest.model), "%s", model);
	RCBOT_DIAG("[RCBOT2] vehicle obstacle armed ahead=%.0f lateral=%.0f entry=%.0f model=%s\n",
		g_obstacleTest.ahead, lateral, entrySpeed, g_obstacleTest.model);
	return true;
}
