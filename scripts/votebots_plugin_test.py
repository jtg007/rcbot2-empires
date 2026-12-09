#!/usr/bin/env python3
"""Offline contract tests for scripting/rcbot2_empires.sp (!votebots majority vote)."""
import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
PLUGIN_SRC = ROOT / "scripting" / "rcbot2_empires.sp"


def extract_function(source: str, signature_prefix: str) -> str:
    idx = source.find(signature_prefix)
    if idx < 0:
        raise AssertionError(f"Function not found: {signature_prefix}")
    brace = source.find("{", idx)
    if brace < 0:
        raise AssertionError(f"Opening brace not found for: {signature_prefix}")
    depth = 0
    for pos in range(brace, len(source)):
        ch = source[pos]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return source[idx : pos + 1]
    raise AssertionError(f"Unclosed brace for: {signature_prefix}")


class VoteBotsContractTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.src = PLUGIN_SRC.read_text(encoding="utf-8")

    def test_votebots_defaults_auto_off_when_bots_disabled_in_config(self) -> None:
        self.assertRegex(
            self.src,
            r'CreateConVar\(\s*"sm_rcbot_votebots_enabled"\s*,\s*"-1"[^;]+-1\.0[^;]+1\.0',
            "sm_rcbot_votebots_enabled must default to -1 (auto: follows server config rcbot_bots_enabled)",
        )
        allowed_fn = extract_function(self.src, "bool IsVoteBotsAllowed(")
        self.assertIn("g_CvarVoteEnabled.IntValue", allowed_fn)
        self.assertIn("if (mode == 0)", allowed_fn)
        self.assertIn("if (mode > 0)", allowed_fn)
        self.assertIn("g_bDefaultBotsCaptured", allowed_fn)
        self.assertIn("return g_bDefaultBotsEnabled;", allowed_fn)

        cmd_fn = extract_function(self.src, "public Action Command_VoteBots(")
        self.assertIn("if (!IsVoteBotsAllowed())", cmd_fn)
        self.assertNotIn("g_CvarVoteEnabled.BoolValue", cmd_fn)

        status_fn = extract_function(self.src, "public Action Command_BotStatus(")
        self.assertIn("if (IsVoteBotsAllowed())", status_fn)
        self.assertIn("bots disabled in server config", status_fn)

        for sig in ("public int Handler_TogglesMenu(", "public int Handler_VoteControlMenu("):
            fn = extract_function(self.src, sig)
            self.assertIn("bool next = !IsVoteBotsAllowed();", fn)
            self.assertIn("g_CvarVoteEnabled.SetInt(next ? 1 : 0);", fn)

    def test_defaults_use_real_majority_vote_without_solo_bypass(self) -> None:
        self.assertRegex(
            self.src,
            r'CreateConVar\(\s*"sm_rcbot_votebots_solo_instant"\s*,\s*"0"',
            "solo_instant must default to 0 so !votebots opens the native vote menu",
        )
        self.assertRegex(
            self.src,
            r'CreateConVar\(\s*"sm_rcbot_votebots_percent"\s*,\s*"0\.50"',
            "votebots_percent must default to 0.50 (simple majority Yes > No)",
        )
        self.assertRegex(
            self.src,
            r'CreateConVar\(\s*"sm_rcbot_votebots_fail_cooldown"\s*,\s*"\d+"',
            "failed/cancelled votes must have a dedicated short anti-spam cooldown ConVar",
        )

    def test_voter_pool_includes_dead_team_players_excludes_bots_and_has_fallback(self) -> None:
        fn = extract_function(self.src, "int CollectEligibleVoteClients(")
        self.assertIn("IsFakeClient(i)", fn)
        self.assertIn("TEAM_NF", fn)
        self.assertIn("TEAM_BE", fn)
        self.assertIn("usedFallback = true;", fn)
        self.assertNotIn(
            "IsPlayerAlive",
            fn,
            "Dead NF/BE players waiting in respawn timer must remain eligible to vote",
        )

        cmd = extract_function(self.src, "public Action Command_VoteBots(")
        self.assertNotIn("IsPlayerAlive", cmd)
        self.assertIn("CollectEligibleVoteClients(", cmd)
        self.assertIn("!usedFallback", cmd)
        self.assertIn("IsVoteInProgress()", cmd)

    def test_native_display_vote_is_checked_and_handles_simple_majority(self) -> None:
        start_fn = extract_function(self.src, "void StartVoteBots(")
        self.assertIn("IsVoteInProgress()", start_fn)
        self.assertIn("voteMenu.VoteResultCallback = Handler_VoteBotsResult;", start_fn)
        self.assertIn("if (!voteMenu.DisplayVote(voters, voterCount, duration))", start_fn)
        self.assertIn("delete voteMenu;", start_fn)

        result_fn = extract_function(self.src, "public void Handler_VoteBotsResult(")
        self.assertIn("yesVotes > noVotes", result_fn)
        self.assertIn("g_CvarVoteFailCooldown.FloatValue", result_fn)
        self.assertIn("g_CvarVoteCooldown.FloatValue", result_fn)

        menu_fn = extract_function(self.src, "public int Handler_VoteBotsMenu(")
        self.assertIn("MenuAction_VoteCancel", menu_fn)
        self.assertIn("g_CvarVoteFailCooldown.FloatValue", menu_fn)

    def test_direct_admin_commands_remain_registered(self) -> None:
        for cmd in (
            "sm_botmenu",
            "sm_bots",
            "sm_addbot",
            "sm_addbots",
            "sm_kickbot",
            "sm_kickbots",
            "sm_botfill",
            "sm_forcevotebots",
        ):
            self.assertRegex(
                self.src,
                rf'RegAdminCmd\(\s*"{re.escape(cmd)}"',
                f"Direct admin command {cmd} must remain intact",
            )

    def test_hardening_numeric_validation_reload_and_cooldown(self) -> None:
        tanks_fn = extract_function(self.src, "public Action Command_BotTanks(")
        self.assertIn("ParseStrictIntArg(", tanks_fn)
        self.assertNotIn("StringToInt(", tanks_fn)

        mincls_fn = extract_function(self.src, "public Action Command_BotMinClass(")
        self.assertIn("ParseStrictIntArg(", mincls_fn)
        self.assertNotIn("StringToInt(", mincls_fn)
        self.assertIn("FormatAllowedClasses(", mincls_fn)

        cache_fn = extract_function(self.src, "bool CacheRCBotConVars(")
        self.assertNotRegex(
            cache_fn,
            r'if\s*\([^)]*==\s*null\)\s*\n\s*g_Cvar\w+\s*=\s*FindConVar\(',
            "CacheRCBotConVars must always re-resolve Core ConVars across Metamod reloads",
        )
        self.assertIn("ClearRCBotConVars();", cache_fn)

        toggle_fn = extract_function(self.src, "Action HandleFeatureToggleCommand(")
        self.assertIn("FindConVar(cvarName)", toggle_fn)

        result_fn = extract_function(self.src, "public void Handler_VoteBotsResult(")
        self.assertIn("if (!ApplyBotsEnabledState(", result_fn)

        status_fn = extract_function(self.src, "public Action Command_BotStatus(")
        self.assertIn("FormatAllowedClasses(", status_fn)
        self.assertIn("AllowedClasses:", status_fn)
        self.assertIn("IdleStandby:", status_fn)

    def test_idle_standby_convars_default_opt_in_and_minimum_delay(self) -> None:
        self.assertRegex(
            self.src,
            r'CreateConVar\(\s*"sm_rcbot_idle_standby"\s*,\s*"0"',
            "sm_rcbot_idle_standby MUST default to 0 (opt-in) so automated 0-human runs never sleep",
        )
        self.assertRegex(
            self.src,
            r'CreateConVar\(\s*"sm_rcbot_idle_standby_delay"\s*,\s*"180"[^;]+15\.0',
            "sm_rcbot_idle_standby_delay must default to 180s with >= 15.0s lower bound",
        )
        self.assertIn(
            "g_CvarIdleStandby.AddChangeHook(OnIdleStandbyConVarChanged);",
            self.src,
        )
        self.assertIn(
            "g_CvarIdleStandbyDelay.AddChangeHook(OnIdleStandbyConVarChanged);",
            self.src,
        )

    def test_idle_standby_triggers_filter_non_humans_and_arm_timer(self) -> None:
        human_fn = extract_function(self.src, "bool IsHumanClientIndex(")
        self.assertIn("IsClientConnected(client)", human_fn)
        self.assertIn("!IsFakeClient(client)", human_fn)
        self.assertIn("!IsClientSourceTV(client)", human_fn)
        self.assertIn("!IsClientReplay(client)", human_fn)

        cfg_fn = extract_function(self.src, "public void OnConfigsExecuted(")
        self.assertIn("ScheduleIdleStandbyIfEmpty(", cfg_fn)
        self.assertIn("ClearIdleStandbyState(", cfg_fn)

        disc_fn = extract_function(self.src, "public void OnClientDisconnect_Post(")
        self.assertIn("CountHumans(false) == 0", disc_fn)
        self.assertIn("ScheduleIdleStandbyIfEmpty(", disc_fn)

        sched_fn = extract_function(self.src, "void ScheduleIdleStandbyIfEmpty(")
        self.assertIn("g_CvarIdleStandby.BoolValue", sched_fn)
        self.assertIn("g_bIdleStandbyParked", sched_fn)
        self.assertIn("CountHumans(false) > 0", sched_fn)
        self.assertIn("AreBotsActiveForIdleStandby()", sched_fn)
        self.assertIn("Timer_IdleStandbyPark", sched_fn)
        self.assertIn("TIMER_FLAG_NO_MAPCHANGE", sched_fn)

    def test_idle_standby_snapshots_quota_mode_and_wakes_idempotently(self) -> None:
        park_fn = extract_function(self.src, "public Action Timer_IdleStandbyPark(")
        self.assertIn("g_bIdleStandbyHadBotsEnabled = g_CvarBotsEnabled.BoolValue;", park_fn)
        self.assertIn("g_bIdleStandbyUsedQuotaFile = IsQuotaFileActive();", park_fn)
        self.assertIn("g_flIdleStandbySavedQuotaInterval =", park_fn)
        self.assertIn("g_bIdleStandbyHadFixedQuota =", park_fn)
        self.assertIn("g_iIdleStandbySavedFixedQuota =", park_fn)
        self.assertIn("g_bIdleStandbyParked = true;", park_fn)
        self.assertIn("EnforceIdleStandbyPark();", park_fn)
        self.assertIn("KickBotsFiltered(TEAM_UNASSIGNED, false, 0)", park_fn)
        self.assertIn("KickBotsFiltered(TEAM_UNASSIGNED, true, 0)", park_fn)

        conn_fn = extract_function(self.src, "public void OnClientConnected(")
        self.assertIn("IsHumanClientIndex(client)", conn_fn)
        self.assertIn("CancelIdleStandbyTimer();", conn_fn)
        self.assertIn("WakeFromIdleStandby(client);", conn_fn)

        put_fn = extract_function(self.src, "public void OnClientPutInServer(")
        self.assertIn("IsHumanClientIndex(client)", put_fn)
        self.assertIn("CancelIdleStandbyTimer();", put_fn)
        self.assertIn("WakeFromIdleStandby(client);", put_fn)

        wake_fn = extract_function(self.src, "void WakeFromIdleStandby(")
        self.assertIn("if (!g_bIdleStandbyParked)", wake_fn)
        # Snapshot must be reset BEFORE writing ConVars/commands for strict idempotency.
        reset_pos = wake_fn.find("ResetIdleStandbySnapshot();")
        enable_pos = wake_fn.find("g_CvarBotsEnabled.SetBool(hadBotsEnabled);")
        self.assertTrue(
            0 <= reset_pos < enable_pos,
            "WakeFromIdleStandby must clear parked snapshot before restoring bots (idempotency)",
        )
        self.assertIn("g_CvarQuotaInterval.SetFloat(savedQuotaInterval);", wake_fn)
        self.assertIn("g_CvarBotQuota.SetInt(savedFixedQuota);", wake_fn)
        self.assertIn("SetMinMaxBots(savedMinBots, savedMaxBots);", wake_fn)

    def test_idle_standby_clears_on_manual_admin_action_or_disable(self) -> None:
        cvar_fn = extract_function(self.src, "public void OnIdleStandbyConVarChanged(")
        self.assertIn("if (!g_CvarIdleStandby.BoolValue)", cvar_fn)
        self.assertIn("ClearIdleStandbyState(", cvar_fn)

        for sig in (
            "bool ApplyBotsEnabledState(",
            "public Action Command_BotFill(",
            "public Action Command_BotQuota(",
            "public Action Command_AddBot(",
            "public Action Command_AddBots(",
            "public int Handler_FillMenu(",
        ):
            fn = extract_function(self.src, sig)
            self.assertIn("ClearIdleStandbyState(", fn, f"{sig} must clear standby state on manual override")


if __name__ == "__main__":
    unittest.main()
