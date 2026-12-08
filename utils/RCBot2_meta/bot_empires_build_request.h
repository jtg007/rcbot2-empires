#ifndef RCBOT_EMPIRES_BUILD_REQUEST_H
#define RCBOT_EMPIRES_BUILD_REQUEST_H

// Players ask the bot commander for a building with one word in team chat (user 2026-12-04).
// The words are those of the SquadControl Plus server plugin, which notifies a human commander.
// Engine-free so it can be unit tested; queue access and replies in bot_empires_build_request.cpp,
// placement in bot_empires_commander_economy.cpp.

#include <cctype>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

namespace EmpiresBuildRequest
{
enum class Kind { None, Refinery, Barracks, Armory, VehicleFactory, RepairPad, Turret, Wall, Radar,
	Targets, Orders, Research, Recycle };

// Placed with emp_build; the others are answered at once from the seat.
inline bool IsBuilding(const Kind kind)
{
	return kind >= Kind::Refinery && kind <= Kind::Radar;
}

inline const char* Label(const Kind kind)
{
	switch (kind)
	{
	case Kind::Refinery: return "Refinery";
	case Kind::Barracks: return "Barracks";
	case Kind::Armory: return "Armory";
	case Kind::VehicleFactory: return "Vehicle factory";
	case Kind::RepairPad: return "Repair pad";
	case Kind::Turret: return "Turret";
	case Kind::Wall: return "Wall";
	case Kind::Radar: return "Radar";
	case Kind::Targets: return "Targets";
	case Kind::Orders: return "Orders";
	case Kind::Research: return "Research";
	case Kind::Recycle: return "Recycle";
	case Kind::None: break;
	}
	return "Building";
}

// The whole message must be the word: "we need a ref" is talk, not a request.
// Strips optional leading Empires map-sector prefixes like "(A4) " or "(C3): ".
inline Kind ParseWord(const char* text)
{
	if (text == nullptr)
		return Kind::None;
	const char* start = text;
	while (*start == ' ' || *start == '\t' || *start == '"' || *start == '\'')
		++start;
	if (*start == '(' || *start == '[')
	{
		const char close = *start == '(' ? ')' : ']';
		const char* q = start + 1;
		while (*q == ' ' || *q == '\t')
			++q;
		int letters = 0;
		while (letters < 2 && ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z')))
		{
			++q;
			++letters;
		}
		if (letters > 0)
		{
			if (*q == '-' || *q == ' ')
				++q;
			int digits = 0;
			while (digits < 2 && (*q >= '0' && *q <= '9'))
			{
				++q;
				++digits;
			}
			while (*q == ' ' || *q == '\t')
				++q;
			if (digits > 0 && *q == close)
			{
				++q;
				while (*q == ' ' || *q == '\t')
					++q;
				if ((*q == ':' || *q == '-') &&
					(q[1] == ' ' || q[1] == '\t' || q[1] == '\0' || q[1] == '"'))
				{
					++q;
					while (*q == ' ' || *q == '\t')
						++q;
				}
				start = q;
			}
		}
	}
	std::string word;
	for (const char* p = start; *p != '\0' && word.size() < 32; ++p)
	{
		const unsigned char c = static_cast<unsigned char>(*p);
		if (c == '"' || c == '\n' || c == '\r')
			continue;
		word += static_cast<char>(std::tolower(c));
	}
	const std::size_t first = word.find_first_not_of(" \t");
	if (first == std::string::npos)
		return Kind::None;
	word = word.substr(first, word.find_last_not_of(" \t") - first + 1);
	// SourceMod chat triggers of the same plugin: !rec, /rec.
	if (word == "!rec" || word == "/rec")
		word = "rec";
	static const struct { const char* word; Kind kind; } kWords[] = {
		{"ref", Kind::Refinery}, {"refinery", Kind::Refinery},
		{"rax", Kind::Barracks}, {"racks", Kind::Barracks}, {"barracks", Kind::Barracks},
		{"armory", Kind::Armory}, {"vf", Kind::VehicleFactory},
		{"rep pad", Kind::RepairPad}, {"repair pad", Kind::RepairPad}, {"repair station", Kind::RepairPad},
		{"rturrets", Kind::Turret}, {"rwalls", Kind::Wall}, {"rradar", Kind::Radar},
		{"targets", Kind::Targets}, {"tar", Kind::Targets}, {"orders", Kind::Orders}, {"research", Kind::Research},
		{"rec", Kind::Recycle},
	};
	for (const auto& entry : kWords)
		if (word == entry.word)
			return entry.kind;
	return Kind::None;
}

// SquadControl Plus "Commander Request" menu: "sc_requestmenu <n>". 0 (squad lead) is not for the commander bot.
inline Kind MenuKind(const int item)
{
	static const Kind kItems[] = {Kind::None, Kind::Targets, Kind::Refinery, Kind::Barracks, Kind::Armory,
		Kind::VehicleFactory, Kind::RepairPad, Kind::Turret, Kind::Wall, Kind::Radar};
	return item >= 0 && item < static_cast<int>(sizeof(kItems) / sizeof(kItems[0])) ? kItems[item] : Kind::None;
}

struct Request
{
	Kind kind = Kind::None;
	int userId = 0;
	float at[3] = {};
	int target = 0;    // Recycle: own structure in the player's view or beside him
	float expires = 0.0f;
	float nextTry = 0.0f;
	int tries = 0;     // placements already tried (walls)
	bool told = false; // the player got a hint and can still fix the reason
	bool noted = false; // told that the commander is out of his vehicle
};

enum class Submit { Queued, Duplicate, Cooldown, Full };

constexpr float kLifetime = 120.0f;      // unanswered requests end after this (the commander may be out building)
constexpr float kNoteAfter = 4.0f;       // still waiting: say so once
constexpr float kPlayerCooldown = 8.0f;  // between two requests of one player
constexpr float kRetry = 2.0f;           // a reason that may pass on its own (someone stands on the point)
constexpr std::size_t kMaxQueued = 4;

// One team's open requests, oldest first.
class Queue
{
public:
	Submit Add(const Kind kind, const int userId, const float x, const float y, const float z, const float now,
		const int target = 0)
	{
		for (std::size_t i = m_requests.size(); i-- > 0;)
			if (now >= m_requests[i].expires)
				m_requests.erase(m_requests.begin() + static_cast<std::ptrdiff_t>(i));
		for (const Request& r : m_requests)
			if (r.userId == userId)
				return r.kind == kind ? Submit::Duplicate : Submit::Cooldown;
		for (std::size_t i = m_last.size(); i-- > 0;)
		{
			if (now - m_last[i].time >= kPlayerCooldown || now < m_last[i].time)
				m_last.erase(m_last.begin() + static_cast<std::ptrdiff_t>(i));
			else if (m_last[i].userId == userId)
				return Submit::Cooldown;
		}
		if (m_requests.size() >= kMaxQueued)
			return Submit::Full;
		Request r;
		r.kind = kind;
		r.userId = userId;
		r.at[0] = x;
		r.at[1] = y;
		r.at[2] = z;
		r.target = target;
		r.expires = now + kLifetime;
		r.nextTry = now;
		m_requests.push_back(r);
		m_last.push_back({userId, now});
		return Submit::Queued;
	}
	// Removes one expired request per call and copies it out.
	bool PopExpired(const float now, Request& out)
	{
		for (std::size_t i = 0; i < m_requests.size(); ++i)
			if (now >= m_requests[i].expires)
			{
				out = m_requests[i];
				m_requests.erase(m_requests.begin() + static_cast<std::ptrdiff_t>(i));
				return true;
			}
		return false;
	}
	// One request that has waited a while, once per request.
	bool Note(const float now, Request& out)
	{
		for (Request& r : m_requests)
			if (!r.noted && !r.told && r.tries == 0 && now - (r.expires - kLifetime) >= kNoteAfter)
			{
				r.noted = true;
				out = r;
				return true;
			}
		return false;
	}
	// Oldest building request that may be tried now.
	bool Next(const float now, Request& out) const
	{
		for (const Request& r : m_requests)
			if (IsBuilding(r.kind) && now >= r.nextTry && now < r.expires)
			{
				out = r;
				return true;
			}
		return false;
	}
	// Oldest request of one kind, removed from the queue.
	bool Take(const Kind kind, Request& out)
	{
		for (std::size_t i = 0; i < m_requests.size(); ++i)
			if (m_requests[i].kind == kind)
			{
				out = m_requests[i];
				m_requests.erase(m_requests.begin() + static_cast<std::ptrdiff_t>(i));
				return true;
			}
		return false;
	}
	bool HasBuilding() const
	{
		for (const Request& r : m_requests)
			if (IsBuilding(r.kind))
				return true;
		return false;
	}
	void Postpone(const int userId, const float now, const bool told = false)
	{
		for (Request& r : m_requests)
			if (r.userId == userId)
			{
				r.nextTry = now + kRetry;
				r.told = r.told || told;
				++r.tries;
			}
	}
	void Remove(const int userId)
	{
		for (std::size_t i = m_requests.size(); i-- > 0;)
			if (m_requests[i].userId == userId)
				m_requests.erase(m_requests.begin() + static_cast<std::ptrdiff_t>(i));
	}
	void Clear()
	{
		m_requests.clear();
		m_last.clear();
	}
	std::size_t Size() const { return m_requests.size(); }

private:
	struct Last { int userId; float time; };
	std::vector<Request> m_requests;
	std::vector<Last> m_last;
};

// Wall line across the direction to the enemy, in front of the player: two end points.
constexpr float kWallAhead = 220.0f;
constexpr float kWallHalfLength = 190.0f;
inline void WallLine(const float x, const float y, const float dirX, const float dirY, float a[2], float b[2])
{
	a[0] = x + dirX * kWallAhead - dirY * kWallHalfLength;
	a[1] = y + dirY * kWallAhead + dirX * kWallHalfLength;
	b[0] = x + dirX * kWallAhead + dirY * kWallHalfLength;
	b[1] = y + dirY * kWallAhead - dirX * kWallHalfLength;
}

// Player names: 31 bytes at most, no quotes or control characters, cut before a split UTF-8 character.
constexpr std::size_t kMaxNameBytes = 31;
inline std::string CleanName(const char* raw, const std::size_t maxBytes = kMaxNameBytes)
{
	std::string out;
	for (const char* p = raw != nullptr ? raw : ""; *p != '\0'; ++p)
	{
		const unsigned char c = static_cast<unsigned char>(*p);
		if (c >= 0x20 && c != 0x7f && c != '"' && !(out.empty() && c == ' '))
			out += *p;
	}
	if (out.size() > maxBytes)
	{
		std::size_t cut = maxBytes;
		while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80)
			--cut;
		out.resize(cut);
	}
	while (!out.empty() && out.back() == ' ')
		out.pop_back();
	return out;
}
} // namespace EmpiresBuildRequest

#endif
