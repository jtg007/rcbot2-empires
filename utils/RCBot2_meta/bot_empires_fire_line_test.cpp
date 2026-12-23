#include <cstdio>
#include <cstdlib>

#include "bot_empires_fire_line.h"

using namespace EmpiresFireLine;

namespace
{

int g_failed = 0;

void Expect(bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failed;
	}
}

void TestBinaryVerifiedMasks()
{
	// Verify exact bitmask constants match hl2sdk-sdk2013 bspflags.h & server_srv.so.
	Expect(kMaskShotNoGrate == 0x46004003u, "MASK_SHOT matches 0x46004003");
	Expect(kMaskSight == 0x46006083u, "MASK_SHOT|MASK_VISIBLE matches 0x46006083");
	Expect(kMaskEmpiresBullet == 0x4600400bu, "Empires FireBullet mask matches 0x4600400b");
	Expect(kMaskEmpiresProjectile == 0x42c0608bu, "Empires shell/missile mask matches 0x42c0608b");
	Expect(kMaskEmpiresGrenade == 0x200400bu, "MASK_SOLID grenade mask matches 0x200400b");
	Expect(kEmpStreetsoffireC3GrateContents == 0x18000008u,
		"emp_streetsoffire C3 METALGRATE001A contents matches 0x18000008");

	Expect(TraceMaskForDelivery(DeliveryMode::HITSCAN_BULLET) == kMaskEmpiresBullet,
		"hitscan uses Empires bullet mask");
	Expect(TraceMaskForDelivery(DeliveryMode::EXPLOSIVE_PROJECTILE) == kMaskEmpiresProjectile,
		"explosive projectile uses CEmpShell/CEmpBaseMissile mask");
	Expect(TraceMaskForDelivery(DeliveryMode::THROWN_GRENADE) == kMaskEmpiresGrenade,
		"thrown grenade uses MASK_SOLID mask");
}

void TestStreetsoffireC3GrateSeparation()
{
	// emp_streetsoffire Sector C3 METAL/METALGRATE001A (b#5900..6380):
	// Optically see-through (bots keep enemy perception), yet blocks Empires bullets,
	// RPGs/shells, and thrown grenades.
	const unsigned c3Grate = kEmpStreetsoffireC3GrateContents;

	Expect(ContentsAllowOpticalSight(c3Grate),
		"C3 metal grate allows optical sight (no artificial blindness)");
	Expect(ContentsBlockDelivery(c3Grate, DeliveryMode::HITSCAN_BULLET),
		"C3 metal grate blocks Empires hitscan bullets");
	Expect(ContentsBlockDelivery(c3Grate, DeliveryMode::EXPLOSIVE_PROJECTILE),
		"C3 metal grate blocks Empires RPGs and tank shells");
	Expect(ContentsBlockDelivery(c3Grate, DeliveryMode::THROWN_GRENADE),
		"C3 metal grate blocks thrown grenades");
	Expect(IsOpticalSightOnlyBarrier(c3Grate, DeliveryMode::HITSCAN_BULLET),
		"C3 metal grate classified as optical-sight-only barrier for bullets");
	Expect(IsOpticalSightOnlyBarrier(c3Grate, DeliveryMode::THROWN_GRENADE),
		"C3 metal grate classified as optical-sight-only barrier for grenades");

	// Solid wall blocks both sight and delivery.
	Expect(!ContentsAllowOpticalSight(kContentsSolid), "solid wall blocks optical sight");
	Expect(ContentsBlockDelivery(kContentsSolid, DeliveryMode::HITSCAN_BULLET), "solid wall blocks bullets");
	Expect(!IsOpticalSightOnlyBarrier(kContentsSolid, DeliveryMode::HITSCAN_BULLET),
		"solid wall is not optical-sight-only");

	// Bulletproof glass (CONTENTS_WINDOW | CONTENTS_TRANSLUCENT): blocked by MASK_SHOT.
	const unsigned windowGlass = kContentsWindow | kContentsTranslucent;
	Expect(!ContentsAllowOpticalSight(windowGlass), "MASK_SHOT|MASK_VISIBLE hits CONTENTS_WINDOW");
	Expect(ContentsBlockDelivery(windowGlass, DeliveryMode::HITSCAN_BULLET), "window blocks bullets");

	// Open air allows both sight and every weapon delivery.
	Expect(ContentsAllowOpticalSight(0u), "air allows optical sight");
	Expect(!ContentsBlockDelivery(0u, DeliveryMode::HITSCAN_BULLET), "air allows bullets");
	Expect(!ContentsBlockDelivery(0u, DeliveryMode::EXPLOSIVE_PROJECTILE), "air allows projectiles");
	Expect(!ContentsBlockDelivery(0u, DeliveryMode::THROWN_GRENADE), "air allows grenades");
}

void TestMultiPointFullFenceVsWaistRailing()
{
	// Case A: Full-height C3 fence (e.g. b#6233, Z=-138..+70, 208 HU tall) —
	// chest, head, and lower torso all hit CONTENTS_GRATE at fraction 0.42.
	LineTraceSample fullFence[3];
	for (int i = 0; i < 3; ++i)
	{
		fullFence[i].fraction = 0.42f;
		fullFence[i].hitContents = kEmpStreetsoffireC3GrateContents;
	}
	const FireLineVerdict fullVerdict = EvaluateMultiPoint(fullFence, 3);
	Expect(fullVerdict == FireLineVerdict::BLOCKED_BY_GRATE,
		"full-height C3 grate fence blocks fire-line with BLOCKED_BY_GRATE");
	Expect(VerdictReason(fullVerdict)[0] == 'g', "grate-blocked reason reported");

	// Case B: Waist-high C3 metal railing (e.g. b#6076, Z=182..226, 44 HU tall) —
	// lower torso (+22) and chest (+38) hit grate, but head (+60) clears the railing!
	LineTraceSample railing[3];
	railing[0].fraction = 0.55f;
	railing[0].hitContents = kEmpStreetsoffireC3GrateContents; // chest hits grate
	railing[1].fraction = 0.99f;
	railing[1].hitTarget = true;                              // head clears railing
	railing[2].fraction = 0.55f;
	railing[2].hitContents = kEmpStreetsoffireC3GrateContents; // lower torso hits grate
	Expect(EvaluateMultiPoint(railing, 3) == FireLineVerdict::CLEAR,
		"standing enemy behind 44 HU waist-high railing stays shootable at head height");

	// Case C: Start-solid inside obstruction never fires.
	LineTraceSample startSolid[1];
	startSolid[0].startSolid = true;
	startSolid[0].fraction = 0.0f;
	Expect(EvaluateMultiPoint(startSolid, 1) == FireLineVerdict::BLOCKED_START_SOLID,
		"start-solid trace blocks fire-line");

	// Case D: Mixed solid + grate failure still surfaces BLOCKED_BY_GRATE.
	LineTraceSample mixed[2];
	mixed[0].fraction = 0.30f;
	mixed[0].hitContents = kContentsSolid;
	mixed[1].fraction = 0.45f;
	mixed[1].hitContents = kEmpStreetsoffireC3GrateContents;
	Expect(EvaluateMultiPoint(mixed, 2) == FireLineVerdict::BLOCKED_BY_GRATE,
		"mixed solid+grate occlusion reports BLOCKED_BY_GRATE");
}

void TestDeliveryClassificationAndStandoff()
{
	Expect(ClassifyWeaponDelivery(true, false, false) == DeliveryMode::MELEE, "melee classification");
	Expect(ClassifyWeaponDelivery(false, true, true) == DeliveryMode::THROWN_GRENADE, "grenade classification");
	Expect(ClassifyWeaponDelivery(false, true, false) == DeliveryMode::EXPLOSIVE_PROJECTILE, "RPG/mortar classification");
	Expect(ClassifyWeaponDelivery(false, false, false) == DeliveryMode::HITSCAN_BULLET, "rifle/SMG classification");

	Expect(!ShouldBreakGrateStandoff(0.0f), "do not break standoff immediately");
	Expect(!ShouldBreakGrateStandoff(1.9f), "do not break standoff before 2.0s");
	Expect(ShouldBreakGrateStandoff(2.0f), "break grate standoff at 2.0s");
	Expect(ShouldBreakGrateStandoff(4.5f), "break grate standoff after 2.0s");

	float standZ[3], duckZ[3];
	PlayerProbeOffsets(false, standZ);
	PlayerProbeOffsets(true, duckZ);
	Expect(standZ[1] > 44.0f, "standing head probe clears 44 HU railing");
	Expect(duckZ[1] < standZ[1], "ducking head probe sits lower than standing");

	// TODO 50: non-solid trigger / restrict map volumes (emp_rainbowroad_b4) never block fire-line.
	Expect(ShouldIgnoreEntityClassForFireLine("emp_eng_restrict"), "ignore emp_eng_restrict");
	Expect(ShouldIgnoreEntityClassForFireLine("emp_comm_restrict"), "ignore emp_comm_restrict");
	Expect(ShouldIgnoreEntityClassForFireLine("trigger_push"), "ignore trigger_push");
	Expect(ShouldIgnoreEntityClassForFireLine("trigger_hurt"), "ignore trigger_hurt");
	Expect(ShouldIgnoreEntityClassForFireLine("emp_resource_point"), "ignore emp_resource_point");
	Expect(ShouldIgnoreEntityClassForFireLine("emp_cap_point"), "ignore emp_cap_point");
	Expect(ShouldIgnoreEntityClassForFireLine("emp_building_vehicle_physbox"), "ignore _physbox");
	Expect(!ShouldIgnoreEntityClassForFireLine("worldspawn"), "worldspawn still blocks");
	Expect(!ShouldIgnoreEntityClassForFireLine("emp_building_nf_barracks"), "buildings still block");
	Expect(!ShouldIgnoreEntityClassForFireLine("emp_vehicle"), "vehicles still block");
	Expect(!ShouldIgnoreEntityClassForFireLine("player"), "players not unconditionally ignored");
}

void TestOpticalSightEntityIgnoreFilter()
{
	// Barracks / Vehicle Factory interior vehicle-only physbox (EF_NODRAW, CollisionGroup=12)
	// and restrict/trigger/cap volumes must never blind CBot::FVisible optical sight.
	Expect(ShouldIgnoreEntityClassForOpticalSight("emp_building_vehicle_physbox"),
		"optical sight ignores emp_building_vehicle_physbox");
	Expect(ShouldIgnoreEntityClassForOpticalSight("emp_building_nf_barracks_physbox"),
		"optical sight ignores emp_building_*_physbox");
	Expect(ShouldIgnoreEntityClassForOpticalSight("emp_comm_restrict"),
		"optical sight ignores emp_comm_restrict");
	Expect(ShouldIgnoreEntityClassForOpticalSight("emp_eng_restrict"),
		"optical sight ignores emp_eng_restrict");
	Expect(ShouldIgnoreEntityClassForOpticalSight("trigger_hurt"),
		"optical sight ignores trigger_*");
	Expect(ShouldIgnoreEntityClassForOpticalSight("emp_cap_point"),
		"optical sight ignores emp_cap_point");
	Expect(ShouldIgnoreEntityClassForOpticalSight("emp_resource_point"),
		"optical sight ignores emp_resource_point");
	Expect(ShouldIgnoreEntityClassForOpticalSight("emp_nf_ammo_crate"),
		"optical sight ignores ammo crate");
	Expect(ShouldIgnoreEntityClassForOpticalSight("emp_imp_health_crate"),
		"optical sight ignores health crate");

	// Solid opaque map props, closed doors, barracks exterior walls, engineer walls, and vehicles still occlude sight.
	Expect(!ShouldIgnoreEntityClassForOpticalSight("func_physbox"),
		"optical sight does not see through generic func_physbox");
	Expect(!ShouldIgnoreEntityClassForOpticalSight("func_physbox_multiplayer"),
		"optical sight does not see through func_physbox_multiplayer");
	Expect(!ShouldIgnoreEntityClassForOpticalSight("func_movelinear"),
		"optical sight does not see through func_movelinear doors");
	Expect(!ShouldIgnoreEntityClassForOpticalSight("func_door"),
		"optical sight does not see through func_door");
	Expect(!ShouldIgnoreEntityClassForOpticalSight("emp_building_barracks"),
		"optical sight still respects barracks solid walls");
	Expect(!ShouldIgnoreEntityClassForOpticalSight("emp_building_nf_barracks"),
		"optical sight still respects NF barracks solid walls");
	Expect(!ShouldIgnoreEntityClassForOpticalSight("emp_building_imp_barracks"),
		"optical sight still respects BE barracks solid walls");
	Expect(!ShouldIgnoreEntityClassForOpticalSight("emp_eng_walls"),
		"optical sight still respects engineer walls");
	Expect(!ShouldIgnoreEntityClassForOpticalSight("emp_vehicle"),
		"optical sight still respects vehicles");
	Expect(!ShouldIgnoreEntityClassForOpticalSight("worldspawn"),
		"optical sight still respects worldspawn");
	Expect(!ShouldIgnoreEntityClassForOpticalSight("player"),
		"optical sight does not ignore players");
	Expect(!ShouldIgnoreEntityClassForOpticalSight(nullptr),
		"optical sight handles nullptr safely");
	Expect(!ShouldIgnoreEntityClassForOpticalSight(""),
		"optical sight handles empty classname safely");
}

} // namespace

int main()
{
	TestBinaryVerifiedMasks();
	TestStreetsoffireC3GrateSeparation();
	TestMultiPointFullFenceVsWaistRailing();
	TestDeliveryClassificationAndStandoff();
	TestOpticalSightEntityIgnoreFilter();

	if (g_failed != 0)
	{
		std::fprintf(stderr, "bot_empires_fire_line_test: %d FAILED\n", g_failed);
		return 1;
	}
	std::printf("bot_empires_fire_line_test: all tests passed\n");
	return 0;
}
