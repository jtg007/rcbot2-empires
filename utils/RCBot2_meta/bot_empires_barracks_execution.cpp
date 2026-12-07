#include "bot_empires_barracks_execution.h"
#include "bot.h"
#include "bot_empires.h"
namespace EmpiresBarracksExecution
{
Status ExecuteNative(Attempt& attempt, const EmpiresNativePlacement::ContextIdentity& context,
	const EmpiresSpatial::SearchResult& search, EmpiresNativePlacement::Diagnostics& diagnostics)
{
	if (!EmpiresIsMatchLive())
		return attempt.status = Status::NativeBuildRejected;
	bool commander = false;
	const bool resolved = EmpiresNativePlacement::ReadCommanderMode(context, commander, &diagnostics);
	return Execute(attempt, search, resolved && commander && helpers != nullptr,
		[&](const EmpiresSpatial::Point& p) {
			return EmpiresPlacementFallback::CanPlaceWithFallback(
				context, Vector(p.x, p.y, p.z), 1, &diagnostics, false).result;
		}, [&](const char* command) {
			if (!EmpiresIsMatchLive())
				return false;
			bool stillCommander = false;
			if (!EmpiresNativePlacement::ReadCommanderMode(context, stillCommander, &diagnostics) || !stillCommander) return false;
			edict_t* player = engine->PEntityOfEntIndex(context.index);
			if (player == nullptr || player->IsFree()) return false;
			helpers->ClientCommand(player, command);
			return true;
		});
}
}
