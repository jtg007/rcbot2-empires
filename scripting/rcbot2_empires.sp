/**
 * RCBot2 Empires Server Control & !votebots
 *
 * Full server-owner administration plugin for RCBot2-Empires:
 * - Interactive admin menu (!botmenu / !rcbot) + SourceMod !admin TopMenu integration
 * - Direct admin commands for adding/kicking bots, fill presets, quota mode, and live toggles
 * - Low-pop !votebots (/votebots, !vb) so players can vote bots ON at low pop and OFF anytime
 * - Optional automatic high-pop bot shutdown and empty-server default restore
 * - Works with or without rcbot2.ext / adminmenu.smx (both are optional dependencies)
 */

#pragma semicolon 1
#pragma newdecls required

#include <sourcemod>

#undef REQUIRE_PLUGIN
#include <adminmenu>
#define REQUIRE_PLUGIN

#undef REQUIRE_EXTENSIONS
#include <rcbot2>
#define REQUIRE_EXTENSIONS

#define PLUGIN_VERSION "1.1.0"

#define TEAM_UNASSIGNED 0
#define TEAM_SPECTATOR  1
#define TEAM_NF         2
#define TEAM_BE         3

#define CLASS_AUTO      -1
#define CLASS_SCOUT     0
#define CLASS_RIFLEMAN  1
#define CLASS_GRENADIER 2
#define CLASS_ENGINEER  3

#define MAX_BULK_ADD    32

public Plugin myinfo =
{
	name = "RCBot2 Empires Control & VoteBots",
	author = "RCBot2-Empires Contributors",
	description = "Admin menu, console controls, and low-pop !votebots for RCBot2 on Empires",
	version = PLUGIN_VERSION,
	url = "https://github.com/jtg007/rcbot2-empires"
};

// Plugin ConVars
ConVar g_CvarVoteEnabled;
ConVar g_CvarVoteMaxHumans;
ConVar g_CvarVoteMinHumans;
ConVar g_CvarVotePercent;
ConVar g_CvarVoteDuration;
ConVar g_CvarVoteCooldown;
ConVar g_CvarVoteFailCooldown;
ConVar g_CvarVoteDelay;
ConVar g_CvarVoteFill;
ConVar g_CvarVoteUseQuota;
ConVar g_CvarVoteSoloInstant;
ConVar g_CvarVoteResetEmpty;
ConVar g_CvarVoteResetMap;
ConVar g_CvarVoteIgnoreSpec;
ConVar g_CvarAutoStopHumans;
ConVar g_CvarIdleStandby;
ConVar g_CvarIdleStandbyDelay;
ConVar g_CvarChatPrefix;

// Cached RCBot2 Metamod ConVars
ConVar g_CvarBotsEnabled;
ConVar g_CvarBotQuota;
ConVar g_CvarEngiBot;
ConVar g_CvarEngiBotMaxHumans;
ConVar g_CvarEngiBotNames;
ConVar g_CvarAutoCommander;
ConVar g_CvarVehicles;
ConVar g_CvarVehicleDrivers;
ConVar g_CvarDynamicClasses;
ConVar g_CvarAllowedClasses;
ConVar g_CvarMinScouts;
ConVar g_CvarMinRiflemen;
ConVar g_CvarMinGrenadiers;
ConVar g_CvarMinEngineers;
ConVar g_CvarWaitForHumanTeam;
ConVar g_CvarQuotaInterval;
ConVar g_CvarIgnoreSpectators;

// Optional native / plugin availability
bool g_bHasNativeIsRCBot = false;
bool g_bHasNativeIsEngibot = false;
bool g_bHasNativeGetMinBots = false;
bool g_bHasNativeGetMaxBots = false;
TopMenu g_hTopMenu = null;
TopMenuObject g_hMenuCategory = INVALID_TOPMENUOBJECT;

// Runtime state
float g_flMapStartTime = 0.0;
float g_flNextVoteTime = 0.0;
bool g_bPendingVoteEnable = false;
bool g_bDefaultBotsCaptured = false;
bool g_bDefaultBotsEnabled = true;
bool g_bVoteOverrideActive = false;

// Fallback cache when rcbot2.ext min/max natives are unavailable
int g_iCachedMinBots = -1;
int g_iCachedMaxBots = -1;

// Paced bulk add queue
#define MAX_ADD_QUEUE   64
int g_iAddQueueTeam[MAX_ADD_QUEUE];
int g_iAddQueueClass[MAX_ADD_QUEUE];
int g_iAddQueueCount = 0;
Handle g_hAddQueueTimer = null;
Handle g_hEmptyResetTimer = null;
Handle g_hIdleStandbyTimer = null;

// Idle standby state (update-safe empty-server park & idempotent human wake)
bool g_bIdleStandbyParked = false;
bool g_bIdleStandbyHadBotsEnabled = false;
bool g_bIdleStandbyUsedQuotaFile = false;
float g_flIdleStandbySavedQuotaInterval = -1.0;
bool g_bIdleStandbyHadFixedQuota = false;
int g_iIdleStandbySavedFixedQuota = 0;
bool g_bIdleStandbySavedMinMax = false;
int g_iIdleStandbySavedMinBots = -1;
int g_iIdleStandbySavedMaxBots = -1;

// Admin menu per-client team selection for Add Bot submenu
int g_iMenuAddTeam[MAXPLAYERS + 1];

// ---------------------------------------------------------------------------
// Plugin lifecycle
// ---------------------------------------------------------------------------

public APLRes AskPluginLoad2(Handle myself, bool late, char[] error, int err_max)
{
	return APLRes_Success;
}

public void OnPluginStart()
{
	CreateConVar("sm_rcbot_empires_version", PLUGIN_VERSION, "RCBot2 Empires Control plugin version.", FCVAR_NOTIFY | FCVAR_DONTRECORD);

	g_CvarVoteEnabled = CreateConVar("sm_rcbot_votebots_enabled", "-1",
		"Enable !votebots player voting (-1 = auto: follow server config rcbot_bots_enabled [off when bots disabled in config], 0 = always off, 1 = always on).", 0, true, -1.0, true, 1.0);
	g_CvarVoteMaxHumans = CreateConVar("sm_rcbot_votebots_max_humans", "12",
		"Maximum human players allowed to vote bots ON (0 = no limit; voting bots OFF is always allowed).", 0, true, 0.0, true, float(MAXPLAYERS));
	g_CvarVoteMinHumans = CreateConVar("sm_rcbot_votebots_min_humans", "1",
		"Minimum human players required to start !votebots.", 0, true, 1.0, true, float(MAXPLAYERS));
	g_CvarVotePercent = CreateConVar("sm_rcbot_votebots_percent", "0.50",
		"Minimum fraction of cast Yes/No votes required for !votebots to pass (0.50 = simple majority Yes > No, up to 1.00).", 0, true, 0.50, true, 1.0);
	g_CvarVoteDuration = CreateConVar("sm_rcbot_votebots_duration", "20",
		"Duration of the !votebots vote menu in seconds (ends immediately once all eligible voters vote).", 0, true, 10.0, true, 60.0);
	g_CvarVoteCooldown = CreateConVar("sm_rcbot_votebots_cooldown", "120",
		"Cooldown in seconds after a passed !votebots vote before another can start.", 0, true, 0.0, true, 3600.0);
	g_CvarVoteFailCooldown = CreateConVar("sm_rcbot_votebots_fail_cooldown", "45",
		"Short anti-spam cooldown in seconds after a rejected or cancelled !votebots vote.", 0, true, 0.0, true, 3600.0);
	g_CvarVoteDelay = CreateConVar("sm_rcbot_votebots_delay", "15",
		"Seconds after map start before !votebots is allowed.", 0, true, 0.0, true, 600.0);
	g_CvarVoteFill = CreateConVar("sm_rcbot_votebots_fill", "10",
		"Target total players (max_bots) when !votebots turns bots ON in min/max mode (0 = keep RCBot2 config.ini limits).", 0, true, 0.0, true, float(MAXPLAYERS));
	g_CvarVoteUseQuota = CreateConVar("sm_rcbot_votebots_use_quota", "0",
		"1 = !votebots ON activates bot_quota.ini (rcbot_bot_quota_interval 10) instead of max_bots fill.", 0, true, 0.0, true, 1.0);
	g_CvarVoteSoloInstant = CreateConVar("sm_rcbot_votebots_solo_instant", "0",
		"0 = always use the native SourceMod vote menu (completes immediately once all eligible humans vote, including solo); 1 = legacy instant solo toggle.", 0, true, 0.0, true, 1.0);
	g_CvarVoteResetEmpty = CreateConVar("sm_rcbot_votebots_reset_empty", "1",
		"1 = restore server's default rcbot_bots_enabled state once all human players disconnect.", 0, true, 0.0, true, 1.0);
	g_CvarVoteResetMap = CreateConVar("sm_rcbot_votebots_reset_map", "0",
		"1 = restore server's default rcbot_bots_enabled state on map change.", 0, true, 0.0, true, 1.0);
	g_CvarVoteIgnoreSpec = CreateConVar("sm_rcbot_votebots_ignore_spec", "1",
		"1 = eligible !votebots voters are humans on NF/BE (alive or respawning), falling back to all connected in-game humans if no human is on NF/BE yet.", 0, true, 0.0, true, 1.0);
	g_CvarAutoStopHumans = CreateConVar("sm_rcbot_autostop_humans", "0",
		"Automatically disable normal bots (rcbot_bots_enabled 0) once at least this many humans are online (0 = off).", 0, true, 0.0, true, float(MAXPLAYERS));
	g_CvarIdleStandby = CreateConVar("sm_rcbot_idle_standby", "0",
		"Opt-in idle standby for 24/7 servers: park active bots to 0 after sm_rcbot_idle_standby_delay seconds with 0 connected humans so sv_hibernate_when_empty can sleep natively, then restore on human connect (0 = off, 1 = on).", 0, true, 0.0, true, 1.0);
	g_CvarIdleStandbyDelay = CreateConVar("sm_rcbot_idle_standby_delay", "180",
		"Seconds with 0 connected human players before sm_rcbot_idle_standby parks bots to 0 (minimum 15).", 0, true, 15.0, true, 3600.0);
	g_CvarChatPrefix = CreateConVar("sm_rcbot_chat_prefix", "[RCBot2]",
		"Prefix for chat and command replies.");

	g_CvarIdleStandby.AddChangeHook(OnIdleStandbyConVarChanged);
	g_CvarIdleStandbyDelay.AddChangeHook(OnIdleStandbyConVarChanged);

	AutoExecConfig(true, "rcbot2_empires");

	// Player commands (also work as !votebots / /votebots / !vb / !botstatus in chat)
	RegConsoleCmd("sm_votebots", Command_VoteBots, "Vote to enable or disable bots (!votebots [on|off|status]).");
	RegConsoleCmd("sm_vb", Command_VoteBots, "Short alias for !votebots.");
	RegConsoleCmd("sm_botstatus", Command_BotStatus, "Display current RCBot2 status and bot counts.");

	// Admin menu & day-to-day bot management
	RegAdminCmd("sm_botmenu", Command_BotMenu, ADMFLAG_GENERIC, "Open the RCBot2 management menu.");
	RegAdminCmd("sm_rcbot", Command_BotMenu, ADMFLAG_GENERIC, "Open the RCBot2 management menu.");
	RegAdminCmd("sm_addbot", Command_AddBot, ADMFLAG_GENERIC, "Add one bot: sm_addbot [class] [team] [name].");
	RegAdminCmd("sm_addbots", Command_AddBots, ADMFLAG_GENERIC, "Add multiple bots: sm_addbots <count> [team] [class].");
	RegAdminCmd("sm_kickbot", Command_KickBot, ADMFLAG_GENERIC, "Kick one normal bot: sm_kickbot [nf|be].");
	RegAdminCmd("sm_kickbots", Command_KickBots, ADMFLAG_GENERIC, "Kick bots: sm_kickbots [all|nf|be|engibots|<count>].");
	RegAdminCmd("sm_forcevotebots", Command_ForceVoteBots, ADMFLAG_VOTE, "Start a !votebots vote immediately: sm_forcevotebots [on|off].");

	// Server-owner configuration switches
	RegAdminCmd("sm_bots", Command_BotsToggle, ADMFLAG_CONFIG, "Master switch for normal bots: sm_bots [on|off|toggle|status].");
	RegAdminCmd("sm_botfill", Command_BotFill, ADMFLAG_CONFIG, "Set auto-fill total player target: sm_botfill <total|off>.");
	RegAdminCmd("sm_botcmd", Command_BotCommander, ADMFLAG_CONFIG, "Toggle bot Auto-Commander: sm_botcmd [on|off|toggle].");
	RegAdminCmd("sm_botveh", Command_BotVehicles, ADMFLAG_CONFIG, "Toggle bot vehicles: sm_botveh [on|off|toggle].");
	RegAdminCmd("sm_bottanks", Command_BotTanks, ADMFLAG_CONFIG, "Set max bot tank drivers per team: sm_bottanks <auto|0..16>.");
	RegAdminCmd("sm_botminclass", Command_BotMinClass, ADMFLAG_CONFIG, "Set minimum bots per class: sm_botminclass <scout|rifle|gren|engi> <0..16>.");
	RegAdminCmd("sm_botengi", Command_BotEngiBot, ADMFLAG_CONFIG, "Toggle buyable EngiBots: sm_botengi [on|off|toggle].");
	RegAdminCmd("sm_botdynclass", Command_BotDynClass, ADMFLAG_CONFIG, "Toggle dynamic bot class switching: sm_botdynclass [on|off|toggle].");
	RegAdminCmd("sm_botquota", Command_BotQuota, ADMFLAG_CONFIG, "Toggle or set bot_quota.ini interval: sm_botquota [on|off|<seconds>].");

	HookEvent("player_team", Event_PlayerTeam, EventHookMode_Post);

	RefreshOptionalFeatures();
	CacheRCBotConVars();

	TopMenu topmenu;
	if (LibraryExists("adminmenu") && (topmenu = GetAdminTopMenu()) != null)
	{
		OnAdminMenuReady(topmenu);
	}
}

public void OnAllPluginsLoaded()
{
	RefreshOptionalFeatures();
	CacheRCBotConVars();
}

public void OnLibraryAdded(const char[] name)
{
	if (StrEqual(name, "RCBot2", false))
	{
		RefreshOptionalFeatures();
		CacheRCBotConVars();
	}
}

public void OnLibraryRemoved(const char[] name)
{
	if (StrEqual(name, "adminmenu"))
	{
		g_hTopMenu = null;
		g_hMenuCategory = INVALID_TOPMENUOBJECT;
	}
	else if (StrEqual(name, "RCBot2", false))
	{
		RefreshOptionalFeatures();
		ClearRCBotConVars();
	}
}

public void OnMapStart()
{
	g_flMapStartTime = GetGameTime();
	g_flNextVoteTime = 0.0;
	g_iAddQueueCount = 0;
	g_hAddQueueTimer = null;
	g_hEmptyResetTimer = null;
	g_hIdleStandbyTimer = null;
	RefreshOptionalFeatures();
	CacheRCBotConVars();
}

public void OnConfigsExecuted()
{
	RefreshOptionalFeatures();
	CacheRCBotConVars();

	if (g_CvarBotsEnabled != null)
	{
		if (!g_bDefaultBotsCaptured)
		{
			g_bDefaultBotsEnabled = g_CvarBotsEnabled.BoolValue;
			g_bDefaultBotsCaptured = true;
		}
		else if (g_bVoteOverrideActive && g_CvarVoteResetMap.BoolValue)
		{
			g_CvarBotsEnabled.SetBool(g_bDefaultBotsEnabled);
			g_bVoteOverrideActive = false;
		}
	}

	if (!g_CvarIdleStandby.BoolValue)
	{
		ClearIdleStandbyState("disabled-on-config");
	}
	else if (g_bIdleStandbyParked)
	{
		if (CountHumans(false) > 0)
		{
			WakeFromIdleStandby(0);
		}
		else if (CacheRCBotConVars())
		{
			EnforceIdleStandbyPark();
		}
	}
	else
	{
		ScheduleIdleStandbyIfEmpty(false);
	}
}

public void OnMapEnd()
{
	g_iAddQueueCount = 0;
	g_hAddQueueTimer = null;
	g_hEmptyResetTimer = null;
	g_hIdleStandbyTimer = null;
}

public void OnClientConnected(int client)
{
	if (!IsHumanClientIndex(client))
	{
		return;
	}
	CancelIdleStandbyTimer();
	WakeFromIdleStandby(client);
}

public void OnClientPutInServer(int client)
{
	if (!IsHumanClientIndex(client))
	{
		return;
	}
	if (g_hEmptyResetTimer != null)
	{
		delete g_hEmptyResetTimer;
		g_hEmptyResetTimer = null;
	}
	CancelIdleStandbyTimer();
	WakeFromIdleStandby(client);
	CheckHighPopAutoStop();
}

public void OnClientDisconnect_Post(int client)
{
	g_iMenuAddTeam[client] = TEAM_UNASSIGNED;

	if (CountHumans(false) == 0)
	{
		if (g_CvarVoteResetEmpty.BoolValue && g_bVoteOverrideActive && g_hEmptyResetTimer == null)
		{
			g_hEmptyResetTimer = CreateTimer(5.0, Timer_CheckEmptyReset, _, TIMER_FLAG_NO_MAPCHANGE);
		}
		ScheduleIdleStandbyIfEmpty(false);
	}
}

public Action Timer_CheckEmptyReset(Handle timer)
{
	g_hEmptyResetTimer = null;
	if (!g_CvarVoteResetEmpty.BoolValue || !g_bVoteOverrideActive || CountHumans(false) > 0)
	{
		return Plugin_Stop;
	}

	CacheRCBotConVars();
	if (g_CvarBotsEnabled != null)
	{
		g_CvarBotsEnabled.SetBool(g_bDefaultBotsEnabled);
	}
	g_bVoteOverrideActive = false;
	LogMessage("All human players left; restored rcbot_bots_enabled to default (%d).", g_bDefaultBotsEnabled ? 1 : 0);
	ScheduleIdleStandbyIfEmpty(false);
	return Plugin_Stop;
}

// ---------------------------------------------------------------------------
// Update-safe idle standby (empty-server park & idempotent human wake)
// ---------------------------------------------------------------------------

bool IsHumanClientIndex(int client)
{
	return (client >= 1 && client <= MaxClients &&
		IsClientConnected(client) &&
		!IsFakeClient(client) &&
		!IsClientSourceTV(client) &&
		!IsClientReplay(client));
}

void CancelIdleStandbyTimer()
{
	if (g_hIdleStandbyTimer != null)
	{
		delete g_hIdleStandbyTimer;
		g_hIdleStandbyTimer = null;
	}
}

void ResetIdleStandbySnapshot()
{
	g_bIdleStandbyParked = false;
	g_bIdleStandbyHadBotsEnabled = false;
	g_bIdleStandbyUsedQuotaFile = false;
	g_flIdleStandbySavedQuotaInterval = -1.0;
	g_bIdleStandbyHadFixedQuota = false;
	g_iIdleStandbySavedFixedQuota = 0;
	g_bIdleStandbySavedMinMax = false;
	g_iIdleStandbySavedMinBots = -1;
	g_iIdleStandbySavedMaxBots = -1;
}

void ClearIdleStandbyState(const char[] reason)
{
	bool wasActive = (g_bIdleStandbyParked || g_hIdleStandbyTimer != null);
	CancelIdleStandbyTimer();
	ResetIdleStandbySnapshot();
	if (wasActive && reason[0] != '\0')
	{
		LogMessage("Idle standby state cleared (%s).", reason);
	}
}

int CountTotalRCBots()
{
	int nf, be, other, enf, ebe, eother;
	CountBotBreakdown(nf, be, other, enf, ebe, eother);
	return nf + be + other + enf + ebe + eother;
}

bool AreBotsActiveForIdleStandby()
{
	if (CountTotalRCBots() > 0)
	{
		return true;
	}
	if (AreBotsEffectivelyOn())
	{
		return true;
	}
	if (g_CvarBotQuota != null && g_CvarBotQuota.IntValue > 0)
	{
		return true;
	}
	return (g_CvarBotsEnabled != null && g_CvarBotsEnabled.BoolValue);
}

void EnforceIdleStandbyPark()
{
	g_iAddQueueCount = 0;
	if (g_CvarQuotaInterval != null && g_CvarQuotaInterval.FloatValue > 0.0)
	{
		g_CvarQuotaInterval.SetFloat(-1.0);
	}
	if (g_CvarBotQuota != null && g_CvarBotQuota.IntValue > 0)
	{
		g_CvarBotQuota.SetInt(0);
	}
	if (g_bIdleStandbySavedMinMax)
	{
		SetMinMaxBots(-1, 0);
	}
	if (g_CvarBotsEnabled != null)
	{
		g_CvarBotsEnabled.SetBool(false);
	}
}

void ScheduleIdleStandbyIfEmpty(bool resetExistingTimer)
{
	if (!g_CvarIdleStandby.BoolValue || g_bIdleStandbyParked)
	{
		return;
	}
	if (CountHumans(false) > 0)
	{
		CancelIdleStandbyTimer();
		return;
	}
	if (!CacheRCBotConVars() || !AreBotsActiveForIdleStandby())
	{
		return;
	}
	if (g_hIdleStandbyTimer != null)
	{
		if (!resetExistingTimer)
		{
			return;
		}
		CancelIdleStandbyTimer();
	}

	float delay = g_CvarIdleStandbyDelay.FloatValue;
	if (delay < 15.0)
	{
		delay = 15.0;
	}
	g_hIdleStandbyTimer = CreateTimer(delay, Timer_IdleStandbyPark, _, TIMER_FLAG_NO_MAPCHANGE);
}

public Action Timer_IdleStandbyPark(Handle timer)
{
	g_hIdleStandbyTimer = null;

	if (!g_CvarIdleStandby.BoolValue || g_bIdleStandbyParked || CountHumans(false) > 0)
	{
		return Plugin_Stop;
	}
	if (!CacheRCBotConVars() || !AreBotsActiveForIdleStandby())
	{
		return Plugin_Stop;
	}

	// Capture active target configuration before parking bots to 0.
	g_bIdleStandbyHadBotsEnabled = g_CvarBotsEnabled.BoolValue;
	g_bIdleStandbyUsedQuotaFile = IsQuotaFileActive();
	g_flIdleStandbySavedQuotaInterval = (g_CvarQuotaInterval != null) ? g_CvarQuotaInterval.FloatValue : -1.0;
	g_bIdleStandbyHadFixedQuota = (g_CvarBotQuota != null);
	g_iIdleStandbySavedFixedQuota = (g_CvarBotQuota != null) ? g_CvarBotQuota.IntValue : 0;
	g_iIdleStandbySavedMinBots = GetCurrentMinBots();
	g_iIdleStandbySavedMaxBots = GetCurrentMaxBots();
	g_bIdleStandbySavedMinMax = (!g_bIdleStandbyUsedQuotaFile && (g_iIdleStandbySavedMinBots > -1 || g_iIdleStandbySavedMaxBots > -1));
	g_bIdleStandbyParked = true;

	EnforceIdleStandbyPark();

	// Kick remaining bots immediately so sv_hibernate_when_empty can sleep natively on Linux & Windows.
	int kickedNormal = KickBotsFiltered(TEAM_UNASSIGNED, false, 0);
	int kickedEngi = KickBotsFiltered(TEAM_UNASSIGNED, true, 0);

	LogMessage("Idle standby parked bots to 0 after %.0fs with 0 humans (kicked=%d normal, %d engibots; mode=%s).",
		g_CvarIdleStandbyDelay.FloatValue, kickedNormal, kickedEngi,
		g_bIdleStandbyUsedQuotaFile ? "bot_quota.ini" : (g_bIdleStandbyHadFixedQuota ? "rcbot_bot_quota" : "min/max"));
	return Plugin_Stop;
}

void WakeFromIdleStandby(int client)
{
	// Idempotent guard: only the first wake transition restores the saved snapshot.
	if (!g_bIdleStandbyParked)
	{
		return;
	}

	bool hadBotsEnabled = g_bIdleStandbyHadBotsEnabled;
	bool usedQuotaFile = g_bIdleStandbyUsedQuotaFile;
	float savedQuotaInterval = g_flIdleStandbySavedQuotaInterval;
	bool hadFixedQuota = g_bIdleStandbyHadFixedQuota;
	int savedFixedQuota = g_iIdleStandbySavedFixedQuota;
	bool savedMinMax = g_bIdleStandbySavedMinMax;
	int savedMinBots = g_iIdleStandbySavedMinBots;
	int savedMaxBots = g_iIdleStandbySavedMaxBots;

	ResetIdleStandbySnapshot();

	if (!CacheRCBotConVars())
	{
		LogMessage("Idle standby wake (client %d) skipped: RCBot2 core ConVars unavailable.", client);
		return;
	}

	// If an admin manually re-enabled bots externally via RCON while parked, do not clobber live settings.
	if (g_CvarBotsEnabled.BoolValue || CountNormalBots() > 0)
	{
		LogMessage("Idle standby wake (client %d): bots already active externally, keeping current config.", client);
		return;
	}

	if (usedQuotaFile && savedQuotaInterval > 0.0 && g_CvarQuotaInterval != null)
	{
		g_CvarQuotaInterval.SetFloat(savedQuotaInterval);
	}
	if (hadFixedQuota && g_CvarBotQuota != null)
	{
		g_CvarBotQuota.SetInt(savedFixedQuota);
	}
	if (savedMinMax)
	{
		SetMinMaxBots(savedMinBots, savedMaxBots);
	}
	g_CvarBotsEnabled.SetBool(hadBotsEnabled);

	LogMessage("Human connected (client %d); idle standby restored bots (enabled=%d, mode=%s).",
		client, hadBotsEnabled ? 1 : 0,
		usedQuotaFile ? "bot_quota.ini" : (hadFixedQuota ? "rcbot_bot_quota" : "min/max"));
}

public void OnIdleStandbyConVarChanged(ConVar convar, const char[] oldValue, const char[] newValue)
{
	if (!g_CvarIdleStandby.BoolValue)
	{
		ClearIdleStandbyState("sm_rcbot_idle_standby=0");
		return;
	}
	if (convar == g_CvarIdleStandbyDelay)
	{
		if (g_hIdleStandbyTimer != null)
		{
			ScheduleIdleStandbyIfEmpty(true);
		}
		return;
	}
	ScheduleIdleStandbyIfEmpty(false);
}

public void Event_PlayerTeam(Event event, const char[] name, bool dontBroadcast)
{
	int client = GetClientOfUserId(event.GetInt("userid"));
	if (client >= 1 && client <= MaxClients && !IsFakeClient(client))
	{
		CheckHighPopAutoStop();
	}
}

// ---------------------------------------------------------------------------
// Feature detection & ConVar helpers
// ---------------------------------------------------------------------------

void RefreshOptionalFeatures()
{
	g_bHasNativeIsRCBot = (GetFeatureStatus(FeatureType_Native, "IsRCBot2Client") == FeatureStatus_Available);
	g_bHasNativeIsEngibot = (GetFeatureStatus(FeatureType_Native, "RCBot2_IsEngibot") == FeatureStatus_Available);
	g_bHasNativeGetMinBots = (GetFeatureStatus(FeatureType_Native, "RCBot2_GetMinBots") == FeatureStatus_Available);
	g_bHasNativeGetMaxBots = (GetFeatureStatus(FeatureType_Native, "RCBot2_GetMaxBots") == FeatureStatus_Available);
}

void ClearRCBotConVars()
{
	g_CvarBotsEnabled = null;
	g_CvarBotQuota = null;
	g_CvarEngiBot = null;
	g_CvarEngiBotMaxHumans = null;
	g_CvarEngiBotNames = null;
	g_CvarAutoCommander = null;
	g_CvarVehicles = null;
	g_CvarVehicleDrivers = null;
	g_CvarDynamicClasses = null;
	g_CvarAllowedClasses = null;
	g_CvarMinScouts = null;
	g_CvarMinRiflemen = null;
	g_CvarMinGrenadiers = null;
	g_CvarMinEngineers = null;
	g_CvarWaitForHumanTeam = null;
	g_CvarQuotaInterval = null;
	g_CvarIgnoreSpectators = null;
}

bool CacheRCBotConVars()
{
	// Always re-resolve via FindConVar so cached handles never go stale across
	// a Metamod unload/reload of the RCBot2 core plugin.
	g_CvarBotsEnabled = FindConVar("rcbot_bots_enabled");
	if (g_CvarBotsEnabled == null)
	{
		ClearRCBotConVars();
		return false;
	}

	g_CvarBotQuota = FindConVar("rcbot_bot_quota");

	g_CvarEngiBot = FindConVar("rcbot_empires_engibot");
	g_CvarEngiBotMaxHumans = FindConVar("rcbot_empires_engibot_max_humans");
	g_CvarEngiBotNames = FindConVar("rcbot_empires_engibot_names");
	g_CvarAutoCommander = FindConVar("rcbot_empires_auto_commander");
	g_CvarVehicles = FindConVar("rcbot_empires_vehicles");
	g_CvarVehicleDrivers = FindConVar("rcbot_empires_vehicle_drivers");
	g_CvarDynamicClasses = FindConVar("rcbot_empires_dynamic_classes");
	g_CvarAllowedClasses = FindConVar("rcbot_empires_allowed_classes");
	g_CvarMinScouts = FindConVar("rcbot_empires_min_scouts");
	g_CvarMinRiflemen = FindConVar("rcbot_empires_min_riflemen");
	g_CvarMinGrenadiers = FindConVar("rcbot_empires_min_grenadiers");
	g_CvarMinEngineers = FindConVar("rcbot_empires_min_engineers");
	g_CvarWaitForHumanTeam = FindConVar("rcbot_wait_for_human_team");
	g_CvarQuotaInterval = FindConVar("rcbot_bot_quota_interval");
	g_CvarIgnoreSpectators = FindConVar("rcbot_ignore_spectators");

	return true;
}

void FormatAllowedClasses(char[] buffer, int maxlen)
{
	g_CvarAllowedClasses = FindConVar("rcbot_empires_allowed_classes");
	if (g_CvarAllowedClasses == null)
	{
		strcopy(buffer, maxlen, "default");
		return;
	}
	g_CvarAllowedClasses.GetString(buffer, maxlen);
	TrimString(buffer);
	if (buffer[0] == '\0')
	{
		strcopy(buffer, maxlen, "default");
	}
}

void GetPrefix(char[] buffer, int maxlen)
{
	g_CvarChatPrefix.GetString(buffer, maxlen);
	TrimString(buffer);
	if (buffer[0] == '\0')
	{
		strcopy(buffer, maxlen, "[RCBot2]");
	}
}

void ReplyPrefix(int client, const char[] fmt, any ...)
{
	char prefix[32];
	GetPrefix(prefix, sizeof(prefix));

	char msg[256];
	VFormat(msg, sizeof(msg), fmt, 3);
	ReplyToCommand(client, "%s %s", prefix, msg);
}

void ChatAllPrefix(const char[] fmt, any ...)
{
	char prefix[32];
	GetPrefix(prefix, sizeof(prefix));

	char msg[256];
	VFormat(msg, sizeof(msg), fmt, 2);
	PrintToChatAll("%s %s", prefix, msg);
}

void ActivityPrefix(int client, const char[] fmt, any ...)
{
	char prefix[36];
	GetPrefix(prefix, sizeof(prefix));
	StrCat(prefix, sizeof(prefix), " ");

	char msg[256];
	VFormat(msg, sizeof(msg), fmt, 3);
	ShowActivity2(client, prefix, "%s", msg);
}

bool EnsureRCBotLoaded(int client)
{
	if (CacheRCBotConVars())
	{
		return true;
	}
	ReplyPrefix(client, "RCBot2 is not loaded on this server.");
	return false;
}

// ---------------------------------------------------------------------------
// Player & bot counting helpers
// ---------------------------------------------------------------------------

bool IsClientRCBot(int client)
{
	if (client < 1 || client > MaxClients || !IsClientConnected(client) || !IsFakeClient(client))
	{
		return false;
	}
	if (IsClientSourceTV(client) || IsClientReplay(client))
	{
		return false;
	}
	if (g_bHasNativeIsRCBot)
	{
		return IsRCBot2Client(client) != 0;
	}
	return true;
}

bool IsClientEngibot(int client)
{
	if (!IsClientRCBot(client))
	{
		return false;
	}
	if (g_bHasNativeIsEngibot)
	{
		return RCBot2_IsEngibot(client);
	}

	// Fallback when rcbot2.ext does not export RCBot2_IsEngibot
	char name[64];
	GetClientName(client, name, sizeof(name));
	if (StrContains(name, "EngiBot ", false) == 0)
	{
		return true;
	}

	g_CvarEngiBotNames = FindConVar("rcbot_empires_engibot_names");
	if (g_CvarEngiBotNames != null)
	{
		char list[256];
		g_CvarEngiBotNames.GetString(list, sizeof(list));
		char parts[8][64];
		int count = ExplodeString(list, ",", parts, sizeof(parts), sizeof(parts[]));
		for (int i = 0; i < count; i++)
		{
			TrimString(parts[i]);
			if (parts[i][0] != '\0' && StrEqual(name, parts[i], false))
			{
				return true;
			}
		}
	}
	return false;
}

int CountHumans(bool playingOnly)
{
	int count = 0;
	for (int i = 1; i <= MaxClients; i++)
	{
		if (!IsClientConnected(i) || IsFakeClient(i) || IsClientSourceTV(i) || IsClientReplay(i))
		{
			continue;
		}
		if (playingOnly)
		{
			if (!IsClientInGame(i))
			{
				continue;
			}
			int team = GetClientTeam(i);
			if (team != TEAM_NF && team != TEAM_BE)
			{
				continue;
			}
		}
		count++;
	}
	return count;
}

void CountHumanBreakdown(int &nf, int &be, int &spec)
{
	nf = 0;
	be = 0;
	spec = 0;
	for (int i = 1; i <= MaxClients; i++)
	{
		if (!IsClientConnected(i) || IsFakeClient(i) || IsClientSourceTV(i) || IsClientReplay(i))
		{
			continue;
		}
		if (!IsClientInGame(i))
		{
			spec++;
			continue;
		}
		int team = GetClientTeam(i);
		if (team == TEAM_NF)
		{
			nf++;
		}
		else if (team == TEAM_BE)
		{
			be++;
		}
		else
		{
			spec++;
		}
	}
}

void CountBotBreakdown(int &normalNF, int &normalBE, int &normalOther, int &engiNF, int &engiBE, int &engiOther)
{
	normalNF = 0;
	normalBE = 0;
	normalOther = 0;
	engiNF = 0;
	engiBE = 0;
	engiOther = 0;

	for (int i = 1; i <= MaxClients; i++)
	{
		if (!IsClientRCBot(i))
		{
			continue;
		}
		int team = IsClientInGame(i) ? GetClientTeam(i) : TEAM_UNASSIGNED;
		if (IsClientEngibot(i))
		{
			if (team == TEAM_NF)
				engiNF++;
			else if (team == TEAM_BE)
				engiBE++;
			else
				engiOther++;
		}
		else
		{
			if (team == TEAM_NF)
				normalNF++;
			else if (team == TEAM_BE)
				normalBE++;
			else
				normalOther++;
		}
	}
}

int CountNormalBots()
{
	int nf, be, other, enf, ebe, eother;
	CountBotBreakdown(nf, be, other, enf, ebe, eother);
	return nf + be + other;
}

int GetCurrentMinBots()
{
	if (g_bHasNativeGetMinBots)
	{
		return RCBot2_GetMinBots();
	}
	return g_iCachedMinBots;
}

int GetCurrentMaxBots()
{
	if (g_bHasNativeGetMaxBots)
	{
		return RCBot2_GetMaxBots();
	}
	return g_iCachedMaxBots;
}

bool IsQuotaFileActive()
{
	g_CvarQuotaInterval = FindConVar("rcbot_bot_quota_interval");
	return (g_CvarQuotaInterval != null && g_CvarQuotaInterval.FloatValue > 0.0);
}

void SetMinMaxBots(int minBots, int maxBots)
{
	// Always clear min_bots before lowering max_bots so RCBot2's validation never rejects it.
	if (minBots <= -1)
	{
		ServerCommand("rcbotd config min_bots -1");
		g_iCachedMinBots = -1;
		ServerCommand("rcbotd config max_bots %d", maxBots);
		g_iCachedMaxBots = maxBots;
	}
	else if (maxBots <= -1)
	{
		ServerCommand("rcbotd config max_bots -1");
		g_iCachedMaxBots = -1;
		ServerCommand("rcbotd config min_bots %d", minBots);
		g_iCachedMinBots = minBots;
	}
	else
	{
		if (maxBots <= minBots)
		{
			maxBots = minBots + 1;
		}
		ServerCommand("rcbotd config min_bots -1");
		ServerCommand("rcbotd config max_bots %d", maxBots);
		ServerCommand("rcbotd config min_bots %d", minBots);
		g_iCachedMinBots = minBots;
		g_iCachedMaxBots = maxBots;
	}
}

// ---------------------------------------------------------------------------
// Parsing helpers
// ---------------------------------------------------------------------------

bool ParseStrictIntArg(const char[] rawArg, int minVal, int maxVal, int &outValue)
{
	char buf[32];
	strcopy(buf, sizeof(buf), rawArg);
	TrimString(buf);
	int len = strlen(buf);
	if (len == 0)
	{
		return false;
	}

	int start = 0;
	if (buf[0] == '+' || buf[0] == '-')
	{
		if (len == 1)
		{
			return false;
		}
		start = 1;
	}
	for (int i = start; i < len; i++)
	{
		if (buf[i] < '0' || buf[i] > '9')
		{
			return false;
		}
	}

	int parsed = 0;
	int consumed = StringToIntEx(buf, parsed, 10);
	if (consumed != len)
	{
		return false;
	}
	if (parsed < minVal || parsed > maxVal)
	{
		return false;
	}
	outValue = parsed;
	return true;
}

bool ParseBoolArg(const char[] arg, bool currentValue, bool &outValue)
{
	if (StrEqual(arg, "1") || StrEqual(arg, "on", false) || StrEqual(arg, "true", false) || StrEqual(arg, "enable", false))
	{
		outValue = true;
		return true;
	}
	if (StrEqual(arg, "0") || StrEqual(arg, "off", false) || StrEqual(arg, "false", false) || StrEqual(arg, "disable", false))
	{
		outValue = false;
		return true;
	}
	if (StrEqual(arg, "toggle", false))
	{
		outValue = !currentValue;
		return true;
	}
	return false;
}

bool ParseTeamArg(const char[] arg, int &teamOut)
{
	if (arg[0] == '\0' || StrEqual(arg, "auto", false) || StrEqual(arg, "0") || StrEqual(arg, "any", false))
	{
		teamOut = TEAM_UNASSIGNED;
		return true;
	}
	if (StrEqual(arg, "nf", false) || StrEqual(arg, "northern", false) || StrEqual(arg, "2"))
	{
		teamOut = TEAM_NF;
		return true;
	}
	if (StrEqual(arg, "be", false) || StrEqual(arg, "brenodi", false) || StrEqual(arg, "imp", false) || StrEqual(arg, "3"))
	{
		teamOut = TEAM_BE;
		return true;
	}
	return false;
}

bool ParseClassArg(const char[] arg, int &classOut)
{
	if (arg[0] == '\0' || StrEqual(arg, "auto", false) || StrEqual(arg, "-1") || StrEqual(arg, "random", false))
	{
		classOut = CLASS_AUTO;
		return true;
	}
	if (StrEqual(arg, "0") || StrEqual(arg, "scout", false) || StrEqual(arg, "s", false))
	{
		classOut = CLASS_SCOUT;
		return true;
	}
	if (StrEqual(arg, "1") || StrEqual(arg, "rifleman", false) || StrEqual(arg, "rifle", false) || StrEqual(arg, "r", false))
	{
		classOut = CLASS_RIFLEMAN;
		return true;
	}
	if (StrEqual(arg, "2") || StrEqual(arg, "grenadier", false) || StrEqual(arg, "gren", false) || StrEqual(arg, "g", false))
	{
		classOut = CLASS_GRENADIER;
		return true;
	}
	if (StrEqual(arg, "3") || StrEqual(arg, "engineer", false) || StrEqual(arg, "engi", false) || StrEqual(arg, "e", false))
	{
		classOut = CLASS_ENGINEER;
		return true;
	}
	return false;
}

void TeamToLabel(int team, char[] buffer, int maxlen)
{
	switch (team)
	{
		case TEAM_NF: strcopy(buffer, maxlen, "NF");
		case TEAM_BE: strcopy(buffer, maxlen, "BE");
		default: strcopy(buffer, maxlen, "Auto");
	}
}

void ClassToLabel(int botClass, char[] buffer, int maxlen)
{
	switch (botClass)
	{
		case CLASS_SCOUT: strcopy(buffer, maxlen, "Scout");
		case CLASS_RIFLEMAN: strcopy(buffer, maxlen, "Rifleman");
		case CLASS_GRENADIER: strcopy(buffer, maxlen, "Grenadier");
		case CLASS_ENGINEER: strcopy(buffer, maxlen, "Engineer");
		default: strcopy(buffer, maxlen, "Auto");
	}
}

// ---------------------------------------------------------------------------
// Core actions (add / kick / fill / toggle / high-pop autostop)
// ---------------------------------------------------------------------------

void IssueAddBot(int botClass, int team, const char[] customName = "")
{
	char clsArg[8];
	char teamArg[8];

	if (botClass >= CLASS_SCOUT && botClass <= CLASS_ENGINEER)
	{
		IntToString(botClass, clsArg, sizeof(clsArg));
	}
	else
	{
		strcopy(clsArg, sizeof(clsArg), "-1");
	}

	if (team == TEAM_NF || team == TEAM_BE)
	{
		IntToString(team, teamArg, sizeof(teamArg));
	}
	else
	{
		strcopy(teamArg, sizeof(teamArg), "0");
	}

	if (customName[0] != '\0')
	{
		// Strip quotes/newlines so ServerCommand cannot be injected.
		char safeName[64];
		strcopy(safeName, sizeof(safeName), customName);
		ReplaceString(safeName, sizeof(safeName), "\"", "");
		ReplaceString(safeName, sizeof(safeName), ";", "");
		ReplaceString(safeName, sizeof(safeName), "\n", "");
		ReplaceString(safeName, sizeof(safeName), "\r", "");
		ServerCommand("rcbotd addbot %s %s \"%s\"", clsArg, teamArg, safeName);
	}
	else if (team == TEAM_NF || team == TEAM_BE)
	{
		ServerCommand("rcbotd addbot %s %s", clsArg, teamArg);
	}
	else if (botClass >= CLASS_SCOUT && botClass <= CLASS_ENGINEER)
	{
		ServerCommand("rcbotd addbot %s", clsArg);
	}
	else
	{
		ServerCommand("rcbotd addbot");
	}
}

void EnsureMaxBotsForManualAdd(int addCount, int client)
{
	if (IsQuotaFileActive())
	{
		return;
	}
	int maxBots = GetCurrentMaxBots();
	if (maxBots <= -1)
	{
		return;
	}
	int activeClients = CountHumans(false) + CountNormalBots() + g_iAddQueueCount;
	int needed = activeClients + addCount;
	if (needed > MaxClients)
	{
		needed = MaxClients;
	}
	if (needed > maxBots)
	{
		int minBots = GetCurrentMinBots();
		SetMinMaxBots(minBots, needed);
		ReplyPrefix(client, "Raised max_bots to %d so auto-fill keeps the added bot(s).", needed);
	}
}

void QueueBulkAddBots(int count, int team, int botClass)
{
	if (count <= 0)
	{
		return;
	}

	// Add the first bot immediately when queue is idle so the admin gets instant feedback.
	int startIndex = 0;
	if (g_iAddQueueCount == 0)
	{
		IssueAddBot(botClass, team);
		startIndex = 1;
	}

	for (int i = startIndex; i < count && g_iAddQueueCount < MAX_ADD_QUEUE; i++)
	{
		g_iAddQueueTeam[g_iAddQueueCount] = team;
		g_iAddQueueClass[g_iAddQueueCount] = botClass;
		g_iAddQueueCount++;
	}

	if (g_iAddQueueCount > 0 && g_hAddQueueTimer == null)
	{
		g_hAddQueueTimer = CreateTimer(0.25, Timer_ProcessAddQueue, _, TIMER_REPEAT | TIMER_FLAG_NO_MAPCHANGE);
	}
}

public Action Timer_ProcessAddQueue(Handle timer)
{
	if (g_iAddQueueCount <= 0 || !CacheRCBotConVars() || !g_CvarBotsEnabled.BoolValue)
	{
		g_iAddQueueCount = 0;
		g_hAddQueueTimer = null;
		return Plugin_Stop;
	}

	int team = g_iAddQueueTeam[0];
	int botClass = g_iAddQueueClass[0];
	for (int i = 1; i < g_iAddQueueCount; i++)
	{
		g_iAddQueueTeam[i - 1] = g_iAddQueueTeam[i];
		g_iAddQueueClass[i - 1] = g_iAddQueueClass[i];
	}
	g_iAddQueueCount--;

	IssueAddBot(botClass, team);

	if (g_iAddQueueCount <= 0)
	{
		g_hAddQueueTimer = null;
		return Plugin_Stop;
	}
	return Plugin_Continue;
}

int KickBotsFiltered(int teamFilter, bool engibotsOnly, int maxToKick)
{
	int kicked = 0;
	for (int i = 1; i <= MaxClients; i++)
	{
		if (maxToKick > 0 && kicked >= maxToKick)
		{
			break;
		}
		if (!IsClientRCBot(i))
		{
			continue;
		}
		bool isEngi = IsClientEngibot(i);
		if (engibotsOnly && !isEngi)
		{
			continue;
		}
		if (!engibotsOnly && isEngi)
		{
			continue;
		}
		if (teamFilter != TEAM_UNASSIGNED)
		{
			int team = IsClientInGame(i) ? GetClientTeam(i) : TEAM_UNASSIGNED;
			if (team != teamFilter)
			{
				continue;
			}
		}
		KickClient(i, "Removed by admin");
		kicked++;
	}
	return kicked;
}

void CheckHighPopAutoStop()
{
	int limit = g_CvarAutoStopHumans.IntValue;
	if (limit <= 0)
	{
		return;
	}
	if (!CacheRCBotConVars() || !g_CvarBotsEnabled.BoolValue)
	{
		return;
	}

	bool ignoreSpec = (g_CvarIgnoreSpectators != null && g_CvarIgnoreSpectators.BoolValue);
	int humans = CountHumans(ignoreSpec);
	if (humans >= limit)
	{
		g_CvarBotsEnabled.SetBool(false);
		g_bVoteOverrideActive = false;
		g_iAddQueueCount = 0;
		ChatAllPrefix("%d human players online (limit %d) - normal bots automatically disabled.", humans, limit);
		LogMessage("Auto-disabled normal bots at %d human players (sm_rcbot_autostop_humans=%d).", humans, limit);
	}
}

bool ApplyBotsEnabledState(bool enable, bool fromVote)
{
	if (!CacheRCBotConVars())
	{
		return false;
	}

	ClearIdleStandbyState(fromVote ? "votebots" : "manual-bots-toggle");

	if (enable)
	{
		g_CvarBotsEnabled.SetBool(true);
		if (fromVote)
		{
			g_bVoteOverrideActive = true;
			if (g_CvarVoteUseQuota.BoolValue)
			{
				if (g_CvarQuotaInterval != null && g_CvarQuotaInterval.FloatValue <= 0.0)
				{
					g_CvarQuotaInterval.SetFloat(10.0);
				}
			}
			else if (!IsQuotaFileActive() && g_CvarVoteFill.IntValue > 0)
			{
				SetMinMaxBots(-1, g_CvarVoteFill.IntValue);
			}
		}
	}
	else
	{
		g_iAddQueueCount = 0;
		g_CvarBotsEnabled.SetBool(false);
		if (fromVote)
		{
			g_bVoteOverrideActive = true;
		}
	}
	return true;
}

bool IsVoteBotsAllowed()
{
	int mode = g_CvarVoteEnabled.IntValue;
	if (mode == 0)
	{
		return false;
	}
	if (mode > 0)
	{
		return true;
	}
	// Auto mode (-1): allow !votebots only when normal bots are enabled in server config.
	if (g_bDefaultBotsCaptured)
	{
		return g_bDefaultBotsEnabled;
	}
	return (g_CvarBotsEnabled != null && g_CvarBotsEnabled.BoolValue);
}

void FormatVoteBotsModeLabel(char[] buffer, int maxlen)
{
	int mode = g_CvarVoteEnabled.IntValue;
	bool allowed = IsVoteBotsAllowed();
	if (mode < 0)
	{
		strcopy(buffer, maxlen, allowed ? "ON (Auto)" : "OFF (Auto)");
	}
	else
	{
		strcopy(buffer, maxlen, allowed ? "ON" : "OFF");
	}
}

bool AreBotsEffectivelyOn()
{
	if (!CacheRCBotConVars() || !g_CvarBotsEnabled.BoolValue)
	{
		return false;
	}
	if (CountNormalBots() > 0)
	{
		return true;
	}
	if (IsQuotaFileActive())
	{
		return true;
	}
	int maxBots = GetCurrentMaxBots();
	int minBots = GetCurrentMinBots();
	if (maxBots > 0 || minBots > 0)
	{
		return true;
	}
	return g_bVoteOverrideActive;
}

// ---------------------------------------------------------------------------
// Public commands: !botstatus and !votebots
// ---------------------------------------------------------------------------

public Action Command_BotStatus(int client, int args)
{
	if (!EnsureRCBotLoaded(client))
	{
		return Plugin_Handled;
	}

	int hNF, hBE, hSpec;
	CountHumanBreakdown(hNF, hBE, hSpec);
	int bNF, bBE, bOther, eNF, eBE, eOther;
	CountBotBreakdown(bNF, bBE, bOther, eNF, eBE, eOther);

	int totalHumans = hNF + hBE + hSpec;
	int totalNormal = bNF + bBE + bOther;
	int totalEngi = eNF + eBE + eOther;

	char fillDesc[64];
	if (IsQuotaFileActive())
	{
		Format(fillDesc, sizeof(fillDesc), "bot_quota.ini (%.0fs)", g_CvarQuotaInterval.FloatValue);
	}
	else
	{
		int minB = GetCurrentMinBots();
		int maxB = GetCurrentMaxBots();
		Format(fillDesc, sizeof(fillDesc), "min=%d max=%d", minB, maxB);
	}

	char allowedClasses[32];
	FormatAllowedClasses(allowedClasses, sizeof(allowedClasses));

	ReplyPrefix(client, "Humans: %d (NF:%d BE:%d Spec:%d) | Bots: %d (NF:%d BE:%d) | EngiBots: %d (NF:%d BE:%d)",
		totalHumans, hNF, hBE, hSpec, totalNormal, bNF, bBE, totalEngi, eNF, eBE);
	ReplyPrefix(client, "Normal Bots: %s | Fill: %s | AutoCmd: %s | Vehicles: %s | DynClass: %s | AllowedClasses: %s | EngiBots: %s | IdleStandby: %s",
		g_CvarBotsEnabled.BoolValue ? "ON" : "OFF",
		fillDesc,
		(g_CvarAutoCommander != null && g_CvarAutoCommander.BoolValue) ? "ON" : "OFF",
		(g_CvarVehicles != null && g_CvarVehicles.BoolValue) ? "ON" : "OFF",
		(g_CvarDynamicClasses != null && g_CvarDynamicClasses.BoolValue) ? "ON" : "OFF",
		allowedClasses,
		(g_CvarEngiBot != null && g_CvarEngiBot.BoolValue) ? "ON" : "OFF",
		g_bIdleStandbyParked ? "PARKED" : (!g_CvarIdleStandby.BoolValue ? "OFF" : (g_hIdleStandbyTimer != null ? "ARMED" : "ON")));

	if (IsVoteBotsAllowed())
	{
		int maxPop = g_CvarVoteMaxHumans.IntValue;
		float rem = g_flNextVoteTime - GetGameTime();
		char voteLabel[24];
		FormatVoteBotsModeLabel(voteLabel, sizeof(voteLabel));
		if (rem > 0.0)
		{
			ReplyPrefix(client, "!votebots: %s (low-pop max %d humans, cooldown %.0fs remaining)", voteLabel, maxPop, rem);
		}
		else
		{
			ReplyPrefix(client, "!votebots: %s (low-pop max %d humans, ready)", voteLabel, maxPop);
		}
	}
	else if (g_CvarVoteEnabled.IntValue < 0)
	{
		ReplyPrefix(client, "!votebots: OFF (auto - bots disabled in server config)");
	}
	else
	{
		ReplyPrefix(client, "!votebots: OFF");
	}
	return Plugin_Handled;
}

// Collects eligible human voters for !votebots into voters[].
// - Bots / fake clients / SourceTV / Replay are NEVER included.
// - When sm_rcbot_votebots_ignore_spec is 1, all connected in-game humans on
//   NF or BE (Team 2/3) are eligible, explicitly including dead players waiting
//   in the respawn timer.
// - Fallback: if no human is on NF/BE yet (or ignore_spec is 0), all connected
//   in-game human clients are eligible.
int CollectEligibleVoteClients(int voters[MAXPLAYERS], bool &usedFallback)
{
	usedFallback = false;
	int count = 0;
	bool ignoreSpec = g_CvarVoteIgnoreSpec.BoolValue;

	if (ignoreSpec)
	{
		for (int i = 1; i <= MaxClients; i++)
		{
			if (!IsClientInGame(i) || IsFakeClient(i) || IsClientSourceTV(i) || IsClientReplay(i))
			{
				continue;
			}
			int team = GetClientTeam(i);
			if (team != TEAM_NF && team != TEAM_BE)
			{
				continue;
			}
			voters[count++] = i;
		}
		if (count > 0)
		{
			return count;
		}
		usedFallback = true;
	}

	for (int i = 1; i <= MaxClients; i++)
	{
		if (!IsClientInGame(i) || IsFakeClient(i) || IsClientSourceTV(i) || IsClientReplay(i))
		{
			continue;
		}
		voters[count++] = i;
	}
	return count;
}

void FormatVoteTargetMode(bool wantEnable, char[] buffer, int maxlen)
{
	if (!wantEnable)
	{
		strcopy(buffer, maxlen, "Kick all normal bots");
		return;
	}

	if (g_CvarVoteUseQuota.BoolValue || IsQuotaFileActive())
	{
		strcopy(buffer, maxlen, "bot_quota.ini");
	}
	else if (g_CvarVoteFill.IntValue > 0)
	{
		Format(buffer, maxlen, "Fill up to %d players", g_CvarVoteFill.IntValue);
	}
	else
	{
		strcopy(buffer, maxlen, "Server config");
	}
}

public Action Command_VoteBots(int client, int args)
{
	if (!EnsureRCBotLoaded(client))
	{
		return Plugin_Handled;
	}

	if (client > 0 && IsFakeClient(client))
	{
		return Plugin_Handled;
	}

	if (!IsVoteBotsAllowed())
	{
		if (g_CvarVoteEnabled.IntValue < 0)
		{
			ReplyPrefix(client, "Player bot voting (!votebots) is disabled because bots are off in server config.");
		}
		else
		{
			ReplyPrefix(client, "Player bot voting (!votebots) is currently disabled.");
		}
		return Plugin_Handled;
	}

	char arg[32];
	if (args >= 1)
	{
		GetCmdArg(1, arg, sizeof(arg));
		TrimString(arg);
		if (StrEqual(arg, "status", false))
		{
			return Command_BotStatus(client, 0);
		}
	}

	int voters[MAXPLAYERS];
	bool usedFallback = false;
	int eligibleHumans = CollectEligibleVoteClients(voters, usedFallback);

	// When at least one human is already on NF/BE and ignore_spec is active,
	// require the initiator to be on NF/BE as well (alive or dead/respawning).
	// If no human is on NF/BE yet (fallback), any connected human may initiate.
	bool ignoreSpec = g_CvarVoteIgnoreSpec.BoolValue;
	if (client > 0 && ignoreSpec && !usedFallback)
	{
		int team = GetClientTeam(client);
		if (team != TEAM_NF && team != TEAM_BE)
		{
			ReplyPrefix(client, "Join NF or BE before using !votebots.");
			return Plugin_Handled;
		}
	}

	bool currentlyOn = AreBotsEffectivelyOn();
	bool wantEnable = !currentlyOn;

	if (arg[0] != '\0')
	{
		if (StrEqual(arg, "on", false) || StrEqual(arg, "1") || StrEqual(arg, "enable", false))
		{
			wantEnable = true;
			if (currentlyOn)
			{
				ReplyPrefix(client, "Bots are already enabled. Type !votebots off to vote them off.");
				return Plugin_Handled;
			}
		}
		else if (StrEqual(arg, "off", false) || StrEqual(arg, "0") || StrEqual(arg, "disable", false))
		{
			wantEnable = false;
			if (!currentlyOn)
			{
				ReplyPrefix(client, "Bots are already disabled. Type !votebots on to vote them on.");
				return Plugin_Handled;
			}
		}
		else
		{
			ReplyPrefix(client, "Usage: !votebots [on|off|status]");
			return Plugin_Handled;
		}
	}

	float now = GetGameTime();
	float delayRem = (g_flMapStartTime + g_CvarVoteDelay.FloatValue) - now;
	if (delayRem > 0.0)
	{
		ReplyPrefix(client, "!votebots will be available in %.0f seconds.", delayRem);
		return Plugin_Handled;
	}

	float cdRem = g_flNextVoteTime - now;
	if (cdRem > 0.0)
	{
		ReplyPrefix(client, "Please wait %.0f seconds before starting another !votebots vote.", cdRem);
		return Plugin_Handled;
	}

	if (IsVoteInProgress())
	{
		ReplyPrefix(client, "Another vote is already in progress.");
		return Plugin_Handled;
	}

	int minHumans = g_CvarVoteMinHumans.IntValue;
	if (eligibleHumans < minHumans)
	{
		ReplyPrefix(client, "At least %d human player(s) required for !votebots (currently %d).", minHumans, eligibleHumans);
		return Plugin_Handled;
	}

	// Low-pop restriction only applies to turning bots ON; players can always vote bots OFF.
	int maxHumans = g_CvarVoteMaxHumans.IntValue;
	if (wantEnable && maxHumans > 0 && eligibleHumans > maxHumans)
	{
		ReplyPrefix(client, "Too many human players online (%d/%d) to vote bots ON.", eligibleHumans, maxHumans);
		return Plugin_Handled;
	}

	StartVoteBots(client, wantEnable, false);
	return Plugin_Handled;
}

public Action Command_ForceVoteBots(int client, int args)
{
	if (!EnsureRCBotLoaded(client))
	{
		return Plugin_Handled;
	}

	if (IsVoteInProgress())
	{
		ReplyPrefix(client, "Another vote is already in progress.");
		return Plugin_Handled;
	}

	bool currentlyOn = AreBotsEffectivelyOn();
	bool wantEnable = !currentlyOn;

	if (args >= 1)
	{
		char arg[32];
		GetCmdArg(1, arg, sizeof(arg));
		if (!ParseBoolArg(arg, currentlyOn, wantEnable))
		{
			ReplyPrefix(client, "Usage: sm_forcevotebots [on|off]");
			return Plugin_Handled;
		}
	}

	StartVoteBots(client, wantEnable, true);
	return Plugin_Handled;
}

void StartVoteBots(int initiator, bool wantEnable, bool forced)
{
	if (!EnsureRCBotLoaded(initiator))
	{
		return;
	}

	if (IsVoteInProgress())
	{
		ReplyPrefix(initiator, "Another vote is already in progress.");
		return;
	}

	int voters[MAXPLAYERS];
	bool usedFallback = false;
	int voterCount = CollectEligibleVoteClients(voters, usedFallback);

	if (voterCount == 0)
	{
		ReplyPrefix(initiator, "No eligible human voters online. Use sm_bots %s instead.", wantEnable ? "on" : "off");
		return;
	}

	// Optional legacy solo-instant bypass (disabled by default; when 0, the native
	// SourceMod vote menu is shown and finishes immediately once the sole voter votes).
	if (voterCount == 1 && !forced && g_CvarVoteSoloInstant.BoolValue)
	{
		if (!ApplyBotsEnabledState(wantEnable, true))
		{
			ReplyPrefix(initiator, "RCBot2 is not loaded on this server - bots unchanged.");
			return;
		}
		g_flNextVoteTime = GetGameTime() + g_CvarVoteCooldown.FloatValue;

		if (initiator > 0)
		{
			ChatAllPrefix("%N %s RCBot2 bots via !votebots.", initiator, wantEnable ? "enabled" : "disabled");
			LogAction(initiator, -1, "\"%L\" %s bots via solo !votebots.", initiator, wantEnable ? "enabled" : "disabled");
		}
		else
		{
			ChatAllPrefix("RCBot2 bots %s via !votebots.", wantEnable ? "enabled" : "disabled");
		}
		return;
	}

	g_bPendingVoteEnable = wantEnable;

	char modeInfo[64];
	FormatVoteTargetMode(wantEnable, modeInfo, sizeof(modeInfo));

	Menu voteMenu = new Menu(Handler_VoteBotsMenu, MenuAction_End | MenuAction_VoteCancel);
	voteMenu.VoteResultCallback = Handler_VoteBotsResult;

	if (wantEnable)
	{
		voteMenu.SetTitle("Enable RCBot2 Bots?\nMode: %s", modeInfo);
		voteMenu.AddItem("yes", "Yes - Enable bots");
		voteMenu.AddItem("no", "No - Keep bots off");
	}
	else
	{
		voteMenu.SetTitle("Disable RCBot2 Bots?\nAction: %s", modeInfo);
		voteMenu.AddItem("yes", "Yes - Disable bots");
		voteMenu.AddItem("no", "No - Keep bots on");
	}

	voteMenu.ExitButton = false;

	// Native SourceMod DisplayVote automatically finishes early as soon as all
	// clients in voters[0..voterCount-1] have cast their vote (including solo).
	int duration = g_CvarVoteDuration.IntValue;
	if (!voteMenu.DisplayVote(voters, voterCount, duration))
	{
		delete voteMenu;
		ReplyPrefix(initiator, "Could not start the bot vote (another vote is already active).");
		return;
	}

	if (initiator > 0)
	{
		ChatAllPrefix("%N started a vote to %s RCBot2 bots (%s) [%d eligible voter%s].",
			initiator, wantEnable ? "ENABLE" : "DISABLE", modeInfo, voterCount, (voterCount == 1) ? "" : "s");
		LogAction(initiator, -1, "\"%L\" started !votebots (%s, voters=%d, fallback=%d).",
			initiator, wantEnable ? "enable" : "disable", voterCount, usedFallback ? 1 : 0);
	}
	else
	{
		ChatAllPrefix("Server started a vote to %s RCBot2 bots (%s) [%d eligible voter%s].",
			wantEnable ? "ENABLE" : "DISABLE", modeInfo, voterCount, (voterCount == 1) ? "" : "s");
	}
}

public int Handler_VoteBotsMenu(Menu menu, MenuAction action, int param1, int param2)
{
	if (action == MenuAction_End)
	{
		delete menu;
	}
	else if (action == MenuAction_VoteCancel)
	{
		if (param1 == VoteCancel_NoVotes)
		{
			ChatAllPrefix("Bot vote failed (no votes cast) - bots unchanged.");
		}
		else
		{
			ChatAllPrefix("Bot vote was cancelled - bots unchanged.");
		}
		g_flNextVoteTime = GetGameTime() + g_CvarVoteFailCooldown.FloatValue;
	}
	return 0;
}

public void Handler_VoteBotsResult(Menu menu, int num_votes, int num_clients, const int[][] client_info, int num_items, const int[][] item_info)
{
	int yesVotes = 0;
	int noVotes = 0;

	char item[16];
	for (int i = 0; i < num_items; i++)
	{
		menu.GetItem(item_info[i][VOTEINFO_ITEM_INDEX], item, sizeof(item));
		if (StrEqual(item, "yes"))
		{
			yesVotes = item_info[i][VOTEINFO_ITEM_VOTES];
		}
		else if (StrEqual(item, "no"))
		{
			noVotes = item_info[i][VOTEINFO_ITEM_VOTES];
		}
	}

	int validVotes = yesVotes + noVotes;
	float needed = g_CvarVotePercent.FloatValue;
	float ratio = (validVotes > 0) ? (float(yesVotes) / float(validVotes)) : 0.0;
	int pct = RoundToNearest(ratio * 100.0);
	int neededPct = RoundToNearest(needed * 100.0);
	bool simpleMajority = (needed <= 0.50);

	// Simple majority requires strictly more Yes than No (Yes > No); higher
	// configured thresholds additionally require reaching sm_rcbot_votebots_percent.
	bool passed = (validVotes > 0 && yesVotes > noVotes && (simpleMajority || (ratio + 0.00001) >= needed));

	if (passed)
	{
		if (!ApplyBotsEnabledState(g_bPendingVoteEnable, true))
		{
			ChatAllPrefix("Vote passed (%d Yes, %d No - %d%%), but RCBot2 is not loaded - bots unchanged.",
				yesVotes, noVotes, pct);
			LogMessage("Bot vote passed (%d Yes, %d No, %d%%) but RCBot2 core was not loaded; vote cooldown not started.",
				yesVotes, noVotes, pct);
			return;
		}
		ChatAllPrefix("Vote passed (%d Yes, %d No - %d%%) - RCBot2 bots %s!",
			yesVotes, noVotes, pct, g_bPendingVoteEnable ? "ENABLED" : "DISABLED");
		LogMessage("Bot vote passed (%d Yes, %d No, %d%%) -> bots %s.",
			yesVotes, noVotes, pct, g_bPendingVoteEnable ? "ENABLED" : "DISABLED");
		g_flNextVoteTime = GetGameTime() + g_CvarVoteCooldown.FloatValue;
	}
	else
	{
		if (simpleMajority)
		{
			ChatAllPrefix("Vote failed (%d Yes, %d No - %d%%; majority Yes > No required) - bots unchanged.",
				yesVotes, noVotes, pct);
		}
		else
		{
			ChatAllPrefix("Vote failed (%d Yes, %d No - %d%%; needed %d%%) - bots unchanged.",
				yesVotes, noVotes, pct, neededPct);
		}
		LogMessage("Bot vote failed (%d Yes, %d No, %d%%; needed %d%%).",
			yesVotes, noVotes, pct, neededPct);
		g_flNextVoteTime = GetGameTime() + g_CvarVoteFailCooldown.FloatValue;
	}
}

// ---------------------------------------------------------------------------
// Direct Admin Commands
// ---------------------------------------------------------------------------

public Action Command_BotsToggle(int client, int args)
{
	if (!EnsureRCBotLoaded(client))
	{
		return Plugin_Handled;
	}

	if (args < 1)
	{
		ReplyPrefix(client, "Normal bots (rcbot_bots_enabled) are currently %s. Usage: sm_bots <on|off|toggle|status>",
			g_CvarBotsEnabled.BoolValue ? "ON" : "OFF");
		return Plugin_Handled;
	}

	char arg[32];
	GetCmdArg(1, arg, sizeof(arg));
	if (StrEqual(arg, "status", false))
	{
		return Command_BotStatus(client, 0);
	}

	bool newValue;
	if (!ParseBoolArg(arg, g_CvarBotsEnabled.BoolValue, newValue))
	{
		ReplyPrefix(client, "Usage: sm_bots <on|off|toggle|status>");
		return Plugin_Handled;
	}

	g_bVoteOverrideActive = false;
	ApplyBotsEnabledState(newValue, false);
	ActivityPrefix(client, "%s normal RCBot2 bots.", newValue ? "enabled" : "disabled");
	LogAction(client, -1, "\"%L\" set rcbot_bots_enabled to %d.", client, newValue ? 1 : 0);
	return Plugin_Handled;
}

public Action Command_AddBot(int client, int args)
{
	if (!EnsureRCBotLoaded(client))
	{
		return Plugin_Handled;
	}

	if (!g_CvarBotsEnabled.BoolValue)
	{
		ReplyPrefix(client, "Normal bots are disabled (rcbot_bots_enabled 0). Use sm_bots on first.");
		return Plugin_Handled;
	}

	int botClass = CLASS_AUTO;
	int team = TEAM_UNASSIGNED;
	char customName[64];
	customName[0] = '\0';

	if (args >= 1)
	{
		char arg1[32];
		GetCmdArg(1, arg1, sizeof(arg1));
		if (!ParseClassArg(arg1, botClass))
		{
			// Allow shorthand: sm_addbot nf / sm_addbot be
			if (ParseTeamArg(arg1, team) && args == 1)
			{
				botClass = CLASS_AUTO;
			}
			else
			{
				ReplyPrefix(client, "Unknown class '%s'. Use: auto, scout(0), rifle(1), gren(2), engi(3).", arg1);
				return Plugin_Handled;
			}
		}
	}

	if (args >= 2)
	{
		char arg2[32];
		GetCmdArg(2, arg2, sizeof(arg2));
		if (!ParseTeamArg(arg2, team))
		{
			ReplyPrefix(client, "Unknown team '%s'. Use: auto(0), nf(2), be(3).", arg2);
			return Plugin_Handled;
		}
	}

	if (args >= 3)
	{
		GetCmdArg(3, customName, sizeof(customName));
		TrimString(customName);
	}

	ClearIdleStandbyState("manual-addbot");
	EnsureMaxBotsForManualAdd(1, client);
	IssueAddBot(botClass, team, customName);

	char teamLabel[16], classLabel[16];
	TeamToLabel(team, teamLabel, sizeof(teamLabel));
	ClassToLabel(botClass, classLabel, sizeof(classLabel));
	if (customName[0] != '\0')
	{
		ActivityPrefix(client, "added bot \"%s\" (Team: %s, Class: %s).", customName, teamLabel, classLabel);
		LogAction(client, -1, "\"%L\" added bot \"%s\" (team=%s class=%s).", client, customName, teamLabel, classLabel);
	}
	else
	{
		ActivityPrefix(client, "added a bot (Team: %s, Class: %s).", teamLabel, classLabel);
		LogAction(client, -1, "\"%L\" added a bot (team=%s class=%s).", client, teamLabel, classLabel);
	}
	return Plugin_Handled;
}

public Action Command_AddBots(int client, int args)
{
	if (!EnsureRCBotLoaded(client))
	{
		return Plugin_Handled;
	}

	if (!g_CvarBotsEnabled.BoolValue)
	{
		ReplyPrefix(client, "Normal bots are disabled (rcbot_bots_enabled 0). Use sm_bots on first.");
		return Plugin_Handled;
	}

	if (args < 1)
	{
		ReplyPrefix(client, "Usage: sm_addbots <count 1-%d> [auto|nf|be] [auto|scout|rifle|gren|engi]", MAX_BULK_ADD);
		return Plugin_Handled;
	}

	char argCount[16];
	GetCmdArg(1, argCount, sizeof(argCount));
	int count = StringToInt(argCount);
	if (count < 1 || count > MAX_BULK_ADD)
	{
		ReplyPrefix(client, "Count must be between 1 and %d.", MAX_BULK_ADD);
		return Plugin_Handled;
	}

	int team = TEAM_UNASSIGNED;
	int botClass = CLASS_AUTO;

	if (args >= 2)
	{
		char argTeam[32];
		GetCmdArg(2, argTeam, sizeof(argTeam));
		if (!ParseTeamArg(argTeam, team))
		{
			ReplyPrefix(client, "Unknown team '%s'. Use: auto(0), nf(2), be(3).", argTeam);
			return Plugin_Handled;
		}
	}

	if (args >= 3)
	{
		char argClass[32];
		GetCmdArg(3, argClass, sizeof(argClass));
		if (!ParseClassArg(argClass, botClass))
		{
			ReplyPrefix(client, "Unknown class '%s'. Use: auto, scout(0), rifle(1), gren(2), engi(3).", argClass);
			return Plugin_Handled;
		}
	}

	ClearIdleStandbyState("manual-addbots");
	EnsureMaxBotsForManualAdd(count, client);
	QueueBulkAddBots(count, team, botClass);

	char teamLabel[16], classLabel[16];
	TeamToLabel(team, teamLabel, sizeof(teamLabel));
	ClassToLabel(botClass, classLabel, sizeof(classLabel));
	ActivityPrefix(client, "adding %d bot(s) (Team: %s, Class: %s).", count, teamLabel, classLabel);
	LogAction(client, -1, "\"%L\" queued %d bot(s) (team=%s class=%s).", client, count, teamLabel, classLabel);
	return Plugin_Handled;
}

public Action Command_KickBot(int client, int args)
{
	if (!EnsureRCBotLoaded(client))
	{
		return Plugin_Handled;
	}

	int team = TEAM_UNASSIGNED;
	if (args >= 1)
	{
		char arg[32];
		GetCmdArg(1, arg, sizeof(arg));
		if (!ParseTeamArg(arg, team))
		{
			ReplyPrefix(client, "Usage: sm_kickbot [auto|nf|be]");
			return Plugin_Handled;
		}
	}

	int kicked = KickBotsFiltered(team, false, 1);
	if (kicked == 0)
	{
		ReplyPrefix(client, "No matching normal bots to kick.");
		return Plugin_Handled;
	}

	char teamLabel[16];
	TeamToLabel(team, teamLabel, sizeof(teamLabel));
	ActivityPrefix(client, "kicked 1 normal bot (Team: %s).", teamLabel);
	LogAction(client, -1, "\"%L\" kicked 1 normal bot (team=%s).", client, teamLabel);
	return Plugin_Handled;
}

public Action Command_KickBots(int client, int args)
{
	if (!EnsureRCBotLoaded(client))
	{
		return Plugin_Handled;
	}

	int team = TEAM_UNASSIGNED;
	bool engibotsOnly = false;
	int limit = 0; // 0 = all matching
	char desc[32] = "all normal bots";

	if (args >= 1)
	{
		char arg[32];
		GetCmdArg(1, arg, sizeof(arg));
		if (StrEqual(arg, "all", false))
		{
			limit = 0;
		}
		else if (StrEqual(arg, "engibots", false) || StrEqual(arg, "engi", false))
		{
			engibotsOnly = true;
			strcopy(desc, sizeof(desc), "all EngiBots");
		}
		else if (StrEqual(arg, "nf", false) || StrEqual(arg, "2"))
		{
			team = TEAM_NF;
			strcopy(desc, sizeof(desc), "NF normal bots");
		}
		else if (StrEqual(arg, "be", false) || StrEqual(arg, "3"))
		{
			team = TEAM_BE;
			strcopy(desc, sizeof(desc), "BE normal bots");
		}
		else
		{
			int count = StringToInt(arg);
			if (count <= 0)
			{
				ReplyPrefix(client, "Usage: sm_kickbots [all|nf|be|engibots|<count>]");
				return Plugin_Handled;
			}
			limit = count;
			Format(desc, sizeof(desc), "%d normal bot(s)", count);
		}
	}

	if (!engibotsOnly && limit == 0)
	{
		g_iAddQueueCount = 0;
	}

	int kicked = KickBotsFiltered(team, engibotsOnly, limit);
	if (kicked == 0)
	{
		ReplyPrefix(client, "No matching bots found to kick (%s).", desc);
		return Plugin_Handled;
	}

	ActivityPrefix(client, "kicked %d bot(s) (%s).", kicked, desc);
	LogAction(client, -1, "\"%L\" kicked %d bot(s) (%s).", client, kicked, desc);
	return Plugin_Handled;
}

public Action Command_BotFill(int client, int args)
{
	if (!EnsureRCBotLoaded(client))
	{
		return Plugin_Handled;
	}

	if (args < 1)
	{
		ReplyPrefix(client, "Current fill: max_bots=%d, min_bots=%d, quota_interval=%.0fs. Usage: sm_botfill <total|off>",
			GetCurrentMaxBots(), GetCurrentMinBots(), g_CvarQuotaInterval != null ? g_CvarQuotaInterval.FloatValue : -1.0);
		return Plugin_Handled;
	}

	char arg[32];
	GetCmdArg(1, arg, sizeof(arg));

	if (StrEqual(arg, "off", false) || StrEqual(arg, "0") || StrEqual(arg, "-1"))
	{
		ClearIdleStandbyState("manual-botfill-off");
		if (g_CvarQuotaInterval != null && g_CvarQuotaInterval.FloatValue > 0.0)
		{
			g_CvarQuotaInterval.SetFloat(-1.0);
		}
		SetMinMaxBots(-1, -1);
		ActivityPrefix(client, "disabled automatic bot fill (min_bots -1, max_bots -1).");
		LogAction(client, -1, "\"%L\" disabled automatic bot fill.", client);
		return Plugin_Handled;
	}

	int target = StringToInt(arg);
	if (target < 2 || target > MaxClients)
	{
		ReplyPrefix(client, "Fill target must be between 2 and %d (or 'off').", MaxClients);
		return Plugin_Handled;
	}

	ClearIdleStandbyState("manual-botfill");
	g_bVoteOverrideActive = false;
	g_CvarBotsEnabled.SetBool(true);
	if (g_CvarQuotaInterval != null && g_CvarQuotaInterval.FloatValue > 0.0)
	{
		g_CvarQuotaInterval.SetFloat(-1.0);
	}
	SetMinMaxBots(-1, target);

	ActivityPrefix(client, "set auto-fill target to %d total players (bots enabled).", target);
	LogAction(client, -1, "\"%L\" set auto-fill target to %d total players.", client, target);
	return Plugin_Handled;
}

Action HandleFeatureToggleCommand(int client, int args, const char[] cvarName, const char[] label, const char[] usage)
{
	if (!EnsureRCBotLoaded(client))
	{
		return Plugin_Handled;
	}
	ConVar cvar = FindConVar(cvarName);
	if (cvar == null)
	{
		ReplyPrefix(client, "ConVar for %s not found.", label);
		return Plugin_Handled;
	}

	bool newValue;
	if (args < 1)
	{
		newValue = !cvar.BoolValue;
	}
	else
	{
		char arg[32];
		GetCmdArg(1, arg, sizeof(arg));
		if (!ParseBoolArg(arg, cvar.BoolValue, newValue))
		{
			ReplyPrefix(client, "Usage: %s", usage);
			return Plugin_Handled;
		}
	}

	cvar.SetBool(newValue);
	ActivityPrefix(client, "%s %s.", newValue ? "enabled" : "disabled", label);
	LogAction(client, -1, "\"%L\" set %s to %d.", client, label, newValue ? 1 : 0);
	return Plugin_Handled;
}

public Action Command_BotCommander(int client, int args)
{
	return HandleFeatureToggleCommand(client, args, "rcbot_empires_auto_commander", "bot Auto-Commander", "sm_botcmd [on|off|toggle]");
}

public Action Command_BotVehicles(int client, int args)
{
	return HandleFeatureToggleCommand(client, args, "rcbot_empires_vehicles", "bot vehicles", "sm_botveh [on|off|toggle]");
}

public Action Command_BotTanks(int client, int args)
{
	if (!EnsureRCBotLoaded(client))
		return Plugin_Handled;
	if (g_CvarVehicleDrivers == null)
	{
		ReplyPrefix(client, "ConVar rcbot_empires_vehicle_drivers not found.");
		return Plugin_Handled;
	}
	if (args < 1)
	{
		int cur = g_CvarVehicleDrivers.IntValue;
		if (cur < 0)
			ReplyPrefix(client, "Bot tank drivers per team: auto. Usage: sm_bottanks <auto|0..16>");
		else
			ReplyPrefix(client, "Bot tank drivers per team: %d. Usage: sm_bottanks <auto|0..16>", cur);
		return Plugin_Handled;
	}
	char arg[32];
	GetCmdArg(1, arg, sizeof(arg));
	TrimString(arg);
	if (StrEqual(arg, "auto", false) || StrEqual(arg, "default", false))
	{
		g_CvarVehicleDrivers.SetInt(-1);
		ReplyPrefix(client, "Bot tank drivers per team set to auto.");
		return Plugin_Handled;
	}
	int count = 0;
	if (!ParseStrictIntArg(arg, 0, 16, count))
	{
		ReplyPrefix(client, "Invalid value '%s'. Usage: sm_bottanks <auto|0..16>", arg);
		return Plugin_Handled;
	}
	g_CvarVehicleDrivers.SetInt(count);
	ReplyPrefix(client, "Bot tank drivers per team set to %d.", count);
	return Plugin_Handled;
}

public Action Command_BotMinClass(int client, int args)
{
	if (!EnsureRCBotLoaded(client))
		return Plugin_Handled;
	if (args < 2)
	{
		char allowedClasses[32];
		FormatAllowedClasses(allowedClasses, sizeof(allowedClasses));
		ReplyPrefix(client, "Usage: sm_botminclass <scout|rifle|gren|engi> <0..16> (allowed=%s)", allowedClasses);
		return Plugin_Handled;
	}
	char clsArg[32], numArg[16];
	GetCmdArg(1, clsArg, sizeof(clsArg));
	GetCmdArg(2, numArg, sizeof(numArg));
	TrimString(clsArg);
	TrimString(numArg);

	int count = 0;
	if (!ParseStrictIntArg(numArg, 0, 16, count))
	{
		ReplyPrefix(client, "Invalid count '%s'. Usage: sm_botminclass <scout|rifle|gren|engi> <0..16>", numArg);
		return Plugin_Handled;
	}

	ConVar target = null;
	char label[24];
	if (StrEqual(clsArg, "scout", false) || StrEqual(clsArg, "scouts", false))
	{
		target = g_CvarMinScouts;
		strcopy(label, sizeof(label), "Scouts");
	}
	else if (StrEqual(clsArg, "rifle", false) || StrEqual(clsArg, "rifleman", false) || StrEqual(clsArg, "riflemen", false))
	{
		target = g_CvarMinRiflemen;
		strcopy(label, sizeof(label), "Riflemen");
	}
	else if (StrEqual(clsArg, "gren", false) || StrEqual(clsArg, "grenadier", false) || StrEqual(clsArg, "grenadiers", false))
	{
		target = g_CvarMinGrenadiers;
		strcopy(label, sizeof(label), "Grenadiers");
	}
	else if (StrEqual(clsArg, "engi", false) || StrEqual(clsArg, "engineer", false) || StrEqual(clsArg, "engineers", false))
	{
		target = g_CvarMinEngineers;
		strcopy(label, sizeof(label), "Engineers");
	}
	if (target == null)
	{
		ReplyPrefix(client, "Unknown class '%s' or ConVar missing. Use scout, rifle, gren, or engi.", clsArg);
		return Plugin_Handled;
	}
	target.SetInt(count);
	ReplyPrefix(client, "Minimum %s per team set to %d.", label, count);
	return Plugin_Handled;
}

public Action Command_BotEngiBot(int client, int args)
{
	return HandleFeatureToggleCommand(client, args, "rcbot_empires_engibot", "buyable EngiBots (/buildengibot)", "sm_botengi [on|off|toggle]");
}

public Action Command_BotDynClass(int client, int args)
{
	return HandleFeatureToggleCommand(client, args, "rcbot_empires_dynamic_classes", "dynamic bot class switching", "sm_botdynclass [on|off|toggle]");
}

public Action Command_BotQuota(int client, int args)
{
	if (!EnsureRCBotLoaded(client))
	{
		return Plugin_Handled;
	}
	if (g_CvarQuotaInterval == null)
	{
		ReplyPrefix(client, "ConVar rcbot_bot_quota_interval not found.");
		return Plugin_Handled;
	}

	if (args < 1)
	{
		ReplyPrefix(client, "bot_quota.ini interval is currently %.1fs (%s). Usage: sm_botquota <on|off|seconds>",
			g_CvarQuotaInterval.FloatValue, IsQuotaFileActive() ? "active" : "disabled");
		return Plugin_Handled;
	}

	char arg[32];
	GetCmdArg(1, arg, sizeof(arg));
	float newInterval;

	if (StrEqual(arg, "on", false))
	{
		newInterval = 10.0;
	}
	else if (StrEqual(arg, "off", false))
	{
		newInterval = -1.0;
	}
	else
	{
		newInterval = StringToFloat(arg);
	}

	ClearIdleStandbyState("manual-botquota");
	g_CvarQuotaInterval.SetFloat(newInterval);
	if (newInterval > 0.0)
	{
		ActivityPrefix(client, "enabled bot_quota.ini mode (interval %.0fs).", newInterval);
	}
	else
	{
		ActivityPrefix(client, "disabled bot_quota.ini mode (using min_bots/max_bots).");
	}
	LogAction(client, -1, "\"%L\" set rcbot_bot_quota_interval to %.1f.", client, newInterval);
	return Plugin_Handled;
}

// ---------------------------------------------------------------------------
// Interactive Admin Menu (!botmenu / !rcbot / !admin integration)
// ---------------------------------------------------------------------------

public Action Command_BotMenu(int client, int args)
{
	if (!EnsureRCBotLoaded(client))
	{
		return Plugin_Handled;
	}

	if (client == 0)
	{
		return Command_BotStatus(client, 0);
	}

	ShowMainBotMenu(client);
	return Plugin_Handled;
}

public void OnAdminMenuReady(Handle aTopMenu)
{
	TopMenu topmenu = TopMenu.FromHandle(aTopMenu);
	if (topmenu == g_hTopMenu)
	{
		return;
	}
	g_hTopMenu = topmenu;

	g_hMenuCategory = g_hTopMenu.FindCategory("rcbot2_empires");
	if (g_hMenuCategory == INVALID_TOPMENUOBJECT)
	{
		g_hMenuCategory = g_hTopMenu.AddCategory("rcbot2_empires", Handler_TopMenuCategory, "sm_botmenu", ADMFLAG_GENERIC);
	}

	if (g_hMenuCategory != INVALID_TOPMENUOBJECT)
	{
		g_hTopMenu.AddItem("rcbot2_open_panel", Handler_TopMenuItem, g_hMenuCategory, "sm_botmenu", ADMFLAG_GENERIC);
		g_hTopMenu.AddItem("rcbot2_toggle_bots", Handler_TopMenuItem, g_hMenuCategory, "sm_bots", ADMFLAG_CONFIG);
		g_hTopMenu.AddItem("rcbot2_fill_presets", Handler_TopMenuItem, g_hMenuCategory, "sm_botfill", ADMFLAG_CONFIG);
		g_hTopMenu.AddItem("rcbot2_vote_ctrl", Handler_TopMenuItem, g_hMenuCategory, "sm_forcevotebots", ADMFLAG_VOTE);
	}
}

public void Handler_TopMenuCategory(TopMenu topmenu, TopMenuAction action, TopMenuObject topobj_id, int param, char[] buffer, int maxlength)
{
	if (action == TopMenuAction_DisplayTitle || action == TopMenuAction_DisplayOption)
	{
		strcopy(buffer, maxlength, "RCBot2 Management");
	}
}

public void Handler_TopMenuItem(TopMenu topmenu, TopMenuAction action, TopMenuObject topobj_id, int param, char[] buffer, int maxlength)
{
	char info[32];
	topmenu.GetObjName(topobj_id, info, sizeof(info));

	if (action == TopMenuAction_DisplayOption)
	{
		if (StrEqual(info, "rcbot2_open_panel"))
		{
			strcopy(buffer, maxlength, "Open RCBot2 Control Panel");
		}
		else if (StrEqual(info, "rcbot2_toggle_bots"))
		{
			CacheRCBotConVars();
			Format(buffer, maxlength, "Normal Bots: [%s]", (g_CvarBotsEnabled != null && g_CvarBotsEnabled.BoolValue) ? "ON" : "OFF");
		}
		else if (StrEqual(info, "rcbot2_fill_presets"))
		{
			strcopy(buffer, maxlength, "Auto-Fill & Quota Presets");
		}
		else if (StrEqual(info, "rcbot2_vote_ctrl"))
		{
			strcopy(buffer, maxlength, "Start / Manage !votebots");
		}
	}
	else if (action == TopMenuAction_SelectOption)
	{
		if (!EnsureRCBotLoaded(param))
		{
			return;
		}
		if (StrEqual(info, "rcbot2_open_panel"))
		{
			ShowMainBotMenu(param);
		}
		else if (StrEqual(info, "rcbot2_toggle_bots"))
		{
			bool next = !g_CvarBotsEnabled.BoolValue;
			g_bVoteOverrideActive = false;
			ApplyBotsEnabledState(next, false);
			ActivityPrefix(param, "%s normal RCBot2 bots.", next ? "enabled" : "disabled");
			LogAction(param, -1, "\"%L\" toggled rcbot_bots_enabled to %d via admin menu.", param, next ? 1 : 0);
			topmenu.Display(param, TopMenuPosition_LastCategory);
		}
		else if (StrEqual(info, "rcbot2_fill_presets"))
		{
			ShowFillMenu(param);
		}
		else if (StrEqual(info, "rcbot2_vote_ctrl"))
		{
			ShowVoteControlMenu(param);
		}
	}
}

void ShowMainBotMenu(int client)
{
	CacheRCBotConVars();

	int hNF, hBE, hSpec;
	CountHumanBreakdown(hNF, hBE, hSpec);
	int bNF, bBE, bOther, eNF, eBE, eOther;
	CountBotBreakdown(bNF, bBE, bOther, eNF, eBE, eOther);

	Menu menu = new Menu(Handler_MainBotMenu);
	menu.SetTitle("RCBot2 Empires Control\nHumans: %d | Bots: %d (NF:%d BE:%d) | EngiBots: %d\nNormal Bots: %s | EngiBots: %s",
		hNF + hBE + hSpec, bNF + bBE + bOther, bNF, bBE, eNF + eBE + eOther,
		(g_CvarBotsEnabled != null && g_CvarBotsEnabled.BoolValue) ? "ON" : "OFF",
		(g_CvarEngiBot != null && g_CvarEngiBot.BoolValue) ? "ON" : "OFF");

	menu.AddItem("add", "Add Bots (Team / Class / Pair)");
	menu.AddItem("kick", "Kick Bots (Single / Team / All)");
	menu.AddItem("fill", "Auto-Fill & Quota Presets");
	menu.AddItem("toggles", "Feature Toggles (Cmd / Veh / EngiBots...)");
	menu.AddItem("votes", "!votebots Controls");
	menu.AddItem("status", "Print Detailed Status to Chat");
	menu.ExitButton = true;
	menu.Display(client, MENU_TIME_FOREVER);
}

public int Handler_MainBotMenu(Menu menu, MenuAction action, int client, int item)
{
	if (action == MenuAction_End)
	{
		delete menu;
	}
	else if (action == MenuAction_Select)
	{
		char info[32];
		menu.GetItem(item, info, sizeof(info));

		if (StrEqual(info, "add"))
		{
			ShowAddBotMenu(client);
		}
		else if (StrEqual(info, "kick"))
		{
			ShowKickBotMenu(client);
		}
		else if (StrEqual(info, "fill"))
		{
			ShowFillMenu(client);
		}
		else if (StrEqual(info, "toggles"))
		{
			ShowTogglesMenu(client);
		}
		else if (StrEqual(info, "votes"))
		{
			ShowVoteControlMenu(client);
		}
		else if (StrEqual(info, "status"))
		{
			Command_BotStatus(client, 0);
			ShowMainBotMenu(client);
		}
	}
	return 0;
}

void ShowAddBotMenu(int client)
{
	Menu menu = new Menu(Handler_AddBotMenu);
	menu.SetTitle("RCBot2 - Add Bots");
	menu.AddItem("add1", "Add 1 Bot (Auto Team & Class)");
	menu.AddItem("add2", "Add 2 Bots (1 NF + 1 BE)");
	menu.AddItem("add4", "Add 4 Bots (Auto Balance)");
	menu.AddItem("nf", "Add Bot to NF (Pick Class...)");
	menu.AddItem("be", "Add Bot to BE (Pick Class...)");
	menu.ExitBackButton = true;
	menu.Display(client, MENU_TIME_FOREVER);
}

public int Handler_AddBotMenu(Menu menu, MenuAction action, int client, int item)
{
	if (action == MenuAction_End)
	{
		delete menu;
	}
	else if (action == MenuAction_Cancel && item == MenuCancel_ExitBack)
	{
		ShowMainBotMenu(client);
	}
	else if (action == MenuAction_Select)
	{
		if (!EnsureRCBotLoaded(client))
		{
			return 0;
		}
		if (!g_CvarBotsEnabled.BoolValue)
		{
			ReplyPrefix(client, "Normal bots are disabled (rcbot_bots_enabled 0). Enable them in Feature Toggles first.");
			ShowAddBotMenu(client);
			return 0;
		}

		char info[16];
		menu.GetItem(item, info, sizeof(info));

		if (StrEqual(info, "add1"))
		{
			EnsureMaxBotsForManualAdd(1, client);
			IssueAddBot(CLASS_AUTO, TEAM_UNASSIGNED);
			ActivityPrefix(client, "added 1 bot.");
			LogAction(client, -1, "\"%L\" added 1 bot via menu.", client);
			ShowAddBotMenu(client);
		}
		else if (StrEqual(info, "add2"))
		{
			EnsureMaxBotsForManualAdd(2, client);
			IssueAddBot(CLASS_AUTO, TEAM_NF);
			IssueAddBot(CLASS_AUTO, TEAM_BE);
			ActivityPrefix(client, "added 2 bots (1 NF, 1 BE).");
			LogAction(client, -1, "\"%L\" added 2 bots (NF+BE) via menu.", client);
			ShowAddBotMenu(client);
		}
		else if (StrEqual(info, "add4"))
		{
			EnsureMaxBotsForManualAdd(4, client);
			QueueBulkAddBots(4, TEAM_UNASSIGNED, CLASS_AUTO);
			ActivityPrefix(client, "adding 4 bots.");
			LogAction(client, -1, "\"%L\" queued 4 bots via menu.", client);
			ShowAddBotMenu(client);
		}
		else if (StrEqual(info, "nf"))
		{
			g_iMenuAddTeam[client] = TEAM_NF;
			ShowAddClassMenu(client, TEAM_NF);
		}
		else if (StrEqual(info, "be"))
		{
			g_iMenuAddTeam[client] = TEAM_BE;
			ShowAddClassMenu(client, TEAM_BE);
		}
	}
	return 0;
}

void ShowAddClassMenu(int client, int team)
{
	char teamLabel[16];
	TeamToLabel(team, teamLabel, sizeof(teamLabel));

	Menu menu = new Menu(Handler_AddClassMenu);
	menu.SetTitle("RCBot2 - Add %s Bot (Choose Class)", teamLabel);
	menu.AddItem("-1", "Auto Class");
	menu.AddItem("0", "Scout");
	menu.AddItem("1", "Rifleman");
	menu.AddItem("2", "Grenadier");
	menu.AddItem("3", "Engineer");
	menu.ExitBackButton = true;
	menu.Display(client, MENU_TIME_FOREVER);
}

public int Handler_AddClassMenu(Menu menu, MenuAction action, int client, int item)
{
	if (action == MenuAction_End)
	{
		delete menu;
	}
	else if (action == MenuAction_Cancel && item == MenuCancel_ExitBack)
	{
		ShowAddBotMenu(client);
	}
	else if (action == MenuAction_Select)
	{
		if (!EnsureRCBotLoaded(client) || !g_CvarBotsEnabled.BoolValue)
		{
			return 0;
		}
		char info[16];
		menu.GetItem(item, info, sizeof(info));
		int botClass = StringToInt(info);
		int team = g_iMenuAddTeam[client];

		EnsureMaxBotsForManualAdd(1, client);
		IssueAddBot(botClass, team);

		char teamLabel[16], classLabel[16];
		TeamToLabel(team, teamLabel, sizeof(teamLabel));
		ClassToLabel(botClass, classLabel, sizeof(classLabel));
		ActivityPrefix(client, "added %s %s bot.", teamLabel, classLabel);
		LogAction(client, -1, "\"%L\" added %s %s bot via menu.", client, teamLabel, classLabel);
		ShowAddClassMenu(client, team);
	}
	return 0;
}

void ShowKickBotMenu(int client)
{
	int bNF, bBE, bOther, eNF, eBE, eOther;
	CountBotBreakdown(bNF, bBE, bOther, eNF, eBE, eOther);

	Menu menu = new Menu(Handler_KickBotMenu);
	menu.SetTitle("RCBot2 - Kick Bots\nNormal: %d (NF:%d BE:%d) | EngiBots: %d",
		bNF + bBE + bOther, bNF, bBE, eNF + eBE + eOther);
	menu.AddItem("one", "Kick 1 Normal Bot (Any)");
	menu.AddItem("nf1", "Kick 1 NF Bot");
	menu.AddItem("be1", "Kick 1 BE Bot");
	menu.AddItem("all", "Kick All Normal Bots (Keeps EngiBots)");
	menu.AddItem("disable", "Disable Normal Bots & Kick All");
	menu.AddItem("engi", "Kick All EngiBots");
	menu.ExitBackButton = true;
	menu.Display(client, MENU_TIME_FOREVER);
}

public int Handler_KickBotMenu(Menu menu, MenuAction action, int client, int item)
{
	if (action == MenuAction_End)
	{
		delete menu;
	}
	else if (action == MenuAction_Cancel && item == MenuCancel_ExitBack)
	{
		ShowMainBotMenu(client);
	}
	else if (action == MenuAction_Select)
	{
		if (!EnsureRCBotLoaded(client))
		{
			return 0;
		}
		char info[16];
		menu.GetItem(item, info, sizeof(info));

		if (StrEqual(info, "one"))
		{
			int kicked = KickBotsFiltered(TEAM_UNASSIGNED, false, 1);
			if (kicked > 0)
			{
				ActivityPrefix(client, "kicked 1 normal bot.");
				LogAction(client, -1, "\"%L\" kicked 1 normal bot via menu.", client);
			}
			else
			{
				ReplyPrefix(client, "No normal bots to kick.");
			}
		}
		else if (StrEqual(info, "nf1"))
		{
			int kicked = KickBotsFiltered(TEAM_NF, false, 1);
			if (kicked > 0)
			{
				ActivityPrefix(client, "kicked 1 NF bot.");
				LogAction(client, -1, "\"%L\" kicked 1 NF bot via menu.", client);
			}
			else
			{
				ReplyPrefix(client, "No NF normal bots to kick.");
			}
		}
		else if (StrEqual(info, "be1"))
		{
			int kicked = KickBotsFiltered(TEAM_BE, false, 1);
			if (kicked > 0)
			{
				ActivityPrefix(client, "kicked 1 BE bot.");
				LogAction(client, -1, "\"%L\" kicked 1 BE bot via menu.", client);
			}
			else
			{
				ReplyPrefix(client, "No BE normal bots to kick.");
			}
		}
		else if (StrEqual(info, "all"))
		{
			g_iAddQueueCount = 0;
			int kicked = KickBotsFiltered(TEAM_UNASSIGNED, false, 0);
			ActivityPrefix(client, "kicked %d normal bot(s).", kicked);
			LogAction(client, -1, "\"%L\" kicked %d normal bot(s) via menu.", client, kicked);
		}
		else if (StrEqual(info, "disable"))
		{
			g_bVoteOverrideActive = false;
			ApplyBotsEnabledState(false, false);
			ActivityPrefix(client, "disabled normal RCBot2 bots.");
			LogAction(client, -1, "\"%L\" disabled normal bots via menu.", client);
		}
		else if (StrEqual(info, "engi"))
		{
			int kicked = KickBotsFiltered(TEAM_UNASSIGNED, true, 0);
			ActivityPrefix(client, "kicked %d EngiBot(s).", kicked);
			LogAction(client, -1, "\"%L\" kicked %d EngiBot(s) via menu.", client, kicked);
		}

		ShowKickBotMenu(client);
	}
	return 0;
}

void ShowFillMenu(int client)
{
	CacheRCBotConVars();

	Menu menu = new Menu(Handler_FillMenu);
	menu.SetTitle("RCBot2 - Auto-Fill & Quota\nMode: %s | max_bots: %d | min_bots: %d",
		IsQuotaFileActive() ? "bot_quota.ini" : "min_bots/max_bots",
		GetCurrentMaxBots(), GetCurrentMinBots());

	menu.AddItem("fill_off", "Disable Auto-Fill (min=-1, max=-1)");
	menu.AddItem("fill_6", "Fill to 6 Total Players (3v3)");
	menu.AddItem("fill_8", "Fill to 8 Total Players (4v4)");
	menu.AddItem("fill_10", "Fill to 10 Total Players (5v5)");
	menu.AddItem("fill_12", "Fill to 12 Total Players (6v6)");
	menu.AddItem("fill_16", "Fill to 16 Total Players (8v8)");
	menu.AddItem("fill_20", "Fill to 20 Total Players (10v10)");
	menu.AddItem("fill_24", "Fill to 24 Total Players (12v12)");
	menu.AddItem("quota_on", "Use bot_quota.ini (interval 10s)");

	char engiCap[64];
	int cap = (g_CvarEngiBotMaxHumans != null) ? g_CvarEngiBotMaxHumans.IntValue : 0;
	Format(engiCap, sizeof(engiCap), "EngiBot Max Humans Cutoff: %s", cap > 0 ? "Cycle (Now On)" : "Off (0)");
	if (cap > 0)
	{
		Format(engiCap, sizeof(engiCap), "EngiBot Max Humans Cutoff: %d (Cycle)", cap);
	}
	menu.AddItem("engi_cap", engiCap);

	menu.ExitBackButton = true;
	menu.Display(client, MENU_TIME_FOREVER);
}

public int Handler_FillMenu(Menu menu, MenuAction action, int client, int item)
{
	if (action == MenuAction_End)
	{
		delete menu;
	}
	else if (action == MenuAction_Cancel && item == MenuCancel_ExitBack)
	{
		ShowMainBotMenu(client);
	}
	else if (action == MenuAction_Select)
	{
		if (!EnsureRCBotLoaded(client))
		{
			return 0;
		}
		char info[24];
		menu.GetItem(item, info, sizeof(info));

		if (StrEqual(info, "fill_off"))
		{
			ClearIdleStandbyState("menu-fill-off");
			if (g_CvarQuotaInterval != null && g_CvarQuotaInterval.FloatValue > 0.0)
			{
				g_CvarQuotaInterval.SetFloat(-1.0);
			}
			SetMinMaxBots(-1, -1);
			ActivityPrefix(client, "disabled automatic bot fill.");
			LogAction(client, -1, "\"%L\" disabled automatic bot fill via menu.", client);
		}
		else if (StrEqual(info, "quota_on"))
		{
			ClearIdleStandbyState("menu-quota-on");
			g_bVoteOverrideActive = false;
			g_CvarBotsEnabled.SetBool(true);
			if (g_CvarQuotaInterval != null)
			{
				g_CvarQuotaInterval.SetFloat(10.0);
			}
			ActivityPrefix(client, "switched auto-fill to bot_quota.ini (10s interval).");
			LogAction(client, -1, "\"%L\" enabled bot_quota.ini mode via menu.", client);
		}
		else if (StrEqual(info, "engi_cap"))
		{
			if (g_CvarEngiBotMaxHumans != null)
			{
				int cur = g_CvarEngiBotMaxHumans.IntValue;
				int next = 0;
				if (cur == 0) next = 8;
				else if (cur <= 8) next = 10;
				else if (cur <= 10) next = 12;
				else if (cur <= 12) next = 16;
				else if (cur <= 16) next = 20;
				else next = 0;

				g_CvarEngiBotMaxHumans.SetInt(next);
				ActivityPrefix(client, "set EngiBot max-humans cutoff to %d%s.", next, next == 0 ? " (unlimited)" : "");
				LogAction(client, -1, "\"%L\" set rcbot_empires_engibot_max_humans to %d.", client, next);
			}
		}
		else if (StrContains(info, "fill_") == 0)
		{
			int target = StringToInt(info[5]);
			if (target > MaxClients)
			{
				target = MaxClients;
			}
			ClearIdleStandbyState("menu-fill-target");
			g_bVoteOverrideActive = false;
			g_CvarBotsEnabled.SetBool(true);
			if (g_CvarQuotaInterval != null && g_CvarQuotaInterval.FloatValue > 0.0)
			{
				g_CvarQuotaInterval.SetFloat(-1.0);
			}
			SetMinMaxBots(-1, target);
			ActivityPrefix(client, "set auto-fill target to %d total players.", target);
			LogAction(client, -1, "\"%L\" set auto-fill target to %d via menu.", client, target);
		}

		ShowFillMenu(client);
	}
	return 0;
}

void ShowTogglesMenu(int client)
{
	CacheRCBotConVars();

	Menu menu = new Menu(Handler_TogglesMenu);
	menu.SetTitle("RCBot2 - Feature Toggles");

	char line[64];
	Format(line, sizeof(line), "Normal Bots: [%s]", (g_CvarBotsEnabled != null && g_CvarBotsEnabled.BoolValue) ? "ON" : "OFF");
	menu.AddItem("bots", line);

	Format(line, sizeof(line), "Auto-Commander: [%s]", (g_CvarAutoCommander != null && g_CvarAutoCommander.BoolValue) ? "ON" : "OFF");
	menu.AddItem("cmd", line);

	Format(line, sizeof(line), "Bot Vehicles: [%s]", (g_CvarVehicles != null && g_CvarVehicles.BoolValue) ? "ON" : "OFF");
	menu.AddItem("veh", line);

	Format(line, sizeof(line), "Dynamic Classes: [%s]", (g_CvarDynamicClasses != null && g_CvarDynamicClasses.BoolValue) ? "ON" : "OFF");
	menu.AddItem("dyn", line);

	Format(line, sizeof(line), "Buyable EngiBots (/buildengibot): [%s]", (g_CvarEngiBot != null && g_CvarEngiBot.BoolValue) ? "ON" : "OFF");
	menu.AddItem("engi", line);

	Format(line, sizeof(line), "Wait for Human Team: [%s]", (g_CvarWaitForHumanTeam != null && g_CvarWaitForHumanTeam.BoolValue) ? "ON" : "OFF");
	menu.AddItem("wait", line);

	Format(line, sizeof(line), "Ignore Spectators (Quota): [%s]", (g_CvarIgnoreSpectators != null && g_CvarIgnoreSpectators.BoolValue) ? "ON" : "OFF");
	menu.AddItem("spec", line);

	char voteLabel[24];
	FormatVoteBotsModeLabel(voteLabel, sizeof(voteLabel));
	Format(line, sizeof(line), "Player !votebots: [%s]", voteLabel);
	menu.AddItem("vote", line);

	menu.ExitBackButton = true;
	menu.Display(client, MENU_TIME_FOREVER);
}

public int Handler_TogglesMenu(Menu menu, MenuAction action, int client, int item)
{
	if (action == MenuAction_End)
	{
		delete menu;
	}
	else if (action == MenuAction_Cancel && item == MenuCancel_ExitBack)
	{
		ShowMainBotMenu(client);
	}
	else if (action == MenuAction_Select)
	{
		if (!EnsureRCBotLoaded(client))
		{
			return 0;
		}
		char info[16];
		menu.GetItem(item, info, sizeof(info));

		if (StrEqual(info, "bots"))
		{
			bool next = !g_CvarBotsEnabled.BoolValue;
			g_bVoteOverrideActive = false;
			ApplyBotsEnabledState(next, false);
			ActivityPrefix(client, "%s normal RCBot2 bots.", next ? "enabled" : "disabled");
			LogAction(client, -1, "\"%L\" toggled rcbot_bots_enabled to %d.", client, next ? 1 : 0);
		}
		else if (StrEqual(info, "cmd") && g_CvarAutoCommander != null)
		{
			bool next = !g_CvarAutoCommander.BoolValue;
			g_CvarAutoCommander.SetBool(next);
			ActivityPrefix(client, "%s bot Auto-Commander.", next ? "enabled" : "disabled");
		}
		else if (StrEqual(info, "veh") && g_CvarVehicles != null)
		{
			bool next = !g_CvarVehicles.BoolValue;
			g_CvarVehicles.SetBool(next);
			ActivityPrefix(client, "%s bot vehicles.", next ? "enabled" : "disabled");
		}
		else if (StrEqual(info, "dyn") && g_CvarDynamicClasses != null)
		{
			bool next = !g_CvarDynamicClasses.BoolValue;
			g_CvarDynamicClasses.SetBool(next);
			ActivityPrefix(client, "%s dynamic bot classes.", next ? "enabled" : "disabled");
		}
		else if (StrEqual(info, "engi") && g_CvarEngiBot != null)
		{
			bool next = !g_CvarEngiBot.BoolValue;
			g_CvarEngiBot.SetBool(next);
			ActivityPrefix(client, "%s buyable EngiBots.", next ? "enabled" : "disabled");
		}
		else if (StrEqual(info, "wait") && g_CvarWaitForHumanTeam != null)
		{
			bool next = !g_CvarWaitForHumanTeam.BoolValue;
			g_CvarWaitForHumanTeam.SetBool(next);
			ActivityPrefix(client, "%s wait-for-human-team.", next ? "enabled" : "disabled");
		}
		else if (StrEqual(info, "spec") && g_CvarIgnoreSpectators != null)
		{
			bool next = !g_CvarIgnoreSpectators.BoolValue;
			g_CvarIgnoreSpectators.SetBool(next);
			ActivityPrefix(client, "%s ignore-spectators for bot quota.", next ? "enabled" : "disabled");
		}
		else if (StrEqual(info, "vote"))
		{
			bool next = !IsVoteBotsAllowed();
			g_CvarVoteEnabled.SetInt(next ? 1 : 0);
			ActivityPrefix(client, "%s player !votebots.", next ? "enabled" : "disabled");
		}

		ShowTogglesMenu(client);
	}
	return 0;
}

void ShowVoteControlMenu(int client)
{
	char voteLabel[24];
	FormatVoteBotsModeLabel(voteLabel, sizeof(voteLabel));

	Menu menu = new Menu(Handler_VoteControlMenu);
	menu.SetTitle("RCBot2 - !votebots Controls\nPlayer Voting: %s | Low-Pop Max: %d humans",
		voteLabel, g_CvarVoteMaxHumans.IntValue);

	menu.AddItem("vote_on", "Start Vote: Enable Bots");
	menu.AddItem("vote_off", "Start Vote: Disable Bots");
	menu.AddItem("cancel", "Cancel Running Vote", IsVoteInProgress() ? ITEMDRAW_DEFAULT : ITEMDRAW_DISABLED);

	char toggleLine[64];
	Format(toggleLine, sizeof(toggleLine), "Player !votebots: [%s]", voteLabel);
	menu.AddItem("toggle", toggleLine);

	menu.AddItem("reset_cd", "Reset !votebots Cooldown");
	menu.ExitBackButton = true;
	menu.Display(client, MENU_TIME_FOREVER);
}

public int Handler_VoteControlMenu(Menu menu, MenuAction action, int client, int item)
{
	if (action == MenuAction_End)
	{
		delete menu;
	}
	else if (action == MenuAction_Cancel && item == MenuCancel_ExitBack)
	{
		ShowMainBotMenu(client);
	}
	else if (action == MenuAction_Select)
	{
		char info[16];
		menu.GetItem(item, info, sizeof(info));

		if (StrEqual(info, "vote_on"))
		{
			if (IsVoteInProgress())
			{
				ReplyPrefix(client, "Another vote is already in progress.");
			}
			else
			{
				StartVoteBots(client, true, true);
			}
		}
		else if (StrEqual(info, "vote_off"))
		{
			if (IsVoteInProgress())
			{
				ReplyPrefix(client, "Another vote is already in progress.");
			}
			else
			{
				StartVoteBots(client, false, true);
			}
		}
		else if (StrEqual(info, "cancel"))
		{
			if (IsVoteInProgress())
			{
				CancelVote();
				ActivityPrefix(client, "cancelled the active vote.");
			}
			ShowVoteControlMenu(client);
		}
		else if (StrEqual(info, "toggle"))
		{
			bool next = !IsVoteBotsAllowed();
			g_CvarVoteEnabled.SetInt(next ? 1 : 0);
			ActivityPrefix(client, "%s player !votebots.", next ? "enabled" : "disabled");
			ShowVoteControlMenu(client);
		}
		else if (StrEqual(info, "reset_cd"))
		{
			g_flNextVoteTime = 0.0;
			ReplyPrefix(client, "!votebots cooldown cleared.");
			ShowVoteControlMenu(client);
		}
	}
	return 0;
}
