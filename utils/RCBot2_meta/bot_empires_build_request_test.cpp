#include "bot_empires_build_request.h"

#include <cmath>

using namespace EmpiresBuildRequest;

namespace
{
int g_failures = 0;
void Check(const bool ok, const char* name)
{
	if (!ok)
	{
		std::printf("FAIL %s\n", name);
		++g_failures;
	}
}
} // namespace

int main()
{
	Check(ParseWord("ref") == Kind::Refinery && ParseWord("\"Refinery\"") == Kind::Refinery, "refinery words");
	Check(ParseWord("\"rax\"\n") == Kind::Barracks && ParseWord(" racks ") == Kind::Barracks, "barracks words");
	Check(ParseWord("rep pad") == Kind::RepairPad && ParseWord("\"Repair Station\"") == Kind::RepairPad, "two-word pad");
	Check(ParseWord("vf") == Kind::VehicleFactory && ParseWord("armory") == Kind::Armory, "vf and armory");
	Check(ParseWord("rturrets") == Kind::Turret && ParseWord("rwalls") == Kind::Wall && ParseWord("rradar") == Kind::Radar,
		"r-words");
	Check(ParseWord("we need a ref") == Kind::None && ParseWord("refs") == Kind::None && ParseWord("") == Kind::None &&
		ParseWord("\"\"") == Kind::None && ParseWord(nullptr) == Kind::None, "talk is no request");

	Check(ParseWord("targets") == Kind::Targets && ParseWord("tar") == Kind::Targets && ParseWord("orders") == Kind::Orders &&
		ParseWord("research") == Kind::Research && ParseWord("\"!rec\"") == Kind::Recycle && ParseWord("record") == Kind::None,
		"words without a building");
	Check(ParseWord("(A4) rax") == Kind::Barracks && ParseWord("\"(C3): vf\"") == Kind::VehicleFactory &&
		ParseWord("(B12) !rec") == Kind::Recycle && ParseWord("(hello) rax") == Kind::None,
		"sector-prefixed build requests");
	Check(MenuKind(1) == Kind::Targets && MenuKind(2) == Kind::Refinery && MenuKind(8) == Kind::Wall && MenuKind(9) == Kind::Radar &&
		MenuKind(0) == Kind::None && MenuKind(10) == Kind::None && MenuKind(-1) == Kind::None, "SquadControl menu");

	Queue q;
	Request r;
	q.Add(Kind::Research, 20, 0, 0, 0, 50.0f);
	q.Add(Kind::Recycle, 21, 0, 0, 0, 50.0f, 77);
	Check(!q.HasBuilding() && !q.Next(51.0f, r), "no building to place");
	q.Add(Kind::Armory, 22, 0, 0, 0, 50.0f);
	Check(q.HasBuilding() && q.Next(51.0f, r) && r.userId == 22, "building after the others");
	Check(q.Take(Kind::Recycle, r) && r.target == 77 && !q.Take(Kind::Recycle, r) && q.Size() == 2, "taken by kind");
	q.Clear();
	Check(q.Add(Kind::Barracks, 5, 1.0f, 2.0f, 3.0f, 100.0f) == Submit::Queued, "first request");
	Check(q.Add(Kind::Barracks, 5, 1.0f, 2.0f, 3.0f, 100.1f) == Submit::Duplicate, "same word again");
	Check(q.Add(Kind::Armory, 5, 1.0f, 2.0f, 3.0f, 100.2f) == Submit::Cooldown, "second word while one is open");
	Check(q.Next(100.0f, r) && r.userId == 5 && r.kind == Kind::Barracks && r.at[1] == 2.0f, "next");
	q.Postpone(5, 100.0f);
	Check(!q.Next(101.0f, r) && q.Next(102.0f, r) && r.tries == 1 && !r.told, "postponed");
	q.Postpone(5, 102.0f, true);
	Check(q.Next(104.0f, r) && r.told, "hint given");
	q.Remove(5);
	Check(q.Size() == 0 && q.Add(Kind::Armory, 5, 0, 0, 0, 107.0f) == Submit::Cooldown, "cooldown after the answer");
	Check(q.Add(Kind::Armory, 5, 0, 0, 0, 116.0f) == Submit::Queued, "cooldown over");
	Check(q.Add(Kind::Armory, 6, 0, 0, 0, 116.0f) == Submit::Queued && q.Add(Kind::Radar, 7, 0, 0, 0, 116.0f) == Submit::Queued &&
		q.Add(Kind::Radar, 8, 0, 0, 0, 116.0f) == Submit::Queued && q.Add(Kind::Radar, 9, 0, 0, 0, 116.0f) == Submit::Full, "full");
	Check(!q.PopExpired(235.0f, r) && q.PopExpired(236.0f, r) && r.userId == 5 && q.Size() == 3, "expired");
	Check(q.Add(Kind::VehicleFactory, 6, 0, 0, 0, 240.0f) == Submit::Queued && q.Size() == 1, "expired requests do not block new ones");
	Check(!q.Note(243.0f, r) && q.Note(244.0f, r) && r.userId == 6 && !q.Note(245.0f, r), "waiting note once");
	q.Clear();
	// New map: the clock restarts below the stored times.
	Check(q.Add(Kind::Radar, 5, 0, 0, 0, 500.0f) == Submit::Queued, "before restart");
	q.Remove(5);
	Check(q.Add(Kind::Radar, 5, 0, 0, 0, 10.0f) == Submit::Queued, "clock restarted");

	float a[2], b[2];
	WallLine(100.0f, 50.0f, 1.0f, 0.0f, a, b);
	Check(a[0] == 320.0f && b[0] == 320.0f && a[1] == 240.0f && b[1] == -140.0f, "wall across the front");

	Check(CleanName("  Al\"pha\n ") == "Alpha", "name cleaned");
	Check(CleanName("0123456789012345678901234567890123456789").size() == 31, "name length");
	const std::string umlaut = CleanName("012345678901234567890123456789\xC3\xBC"); // 30 + 2 bytes
	Check(umlaut.size() == 30, "no split UTF-8 character");
	Check(CleanName("   ").empty() && CleanName(nullptr).empty(), "empty name");

	if (g_failures == 0)
		std::printf("build request tests: PASS\n");
	return g_failures == 0 ? 0 : 1;
}
