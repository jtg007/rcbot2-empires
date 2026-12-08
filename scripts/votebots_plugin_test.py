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


if __name__ == "__main__":
    unittest.main()
