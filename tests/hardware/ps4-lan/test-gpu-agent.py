#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check what gpu-agent.py tests and publishes, with a model of the GitHub API."""

import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
import types
import unittest
from unittest import mock


HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("gpu_agent", HERE / "gpu-agent.py")
AGENT = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(AGENT)

REPO = "owner/repo"
GPU_FILE = "drivers/gpu/ps4gpu/a.c"


def run(sha, repo=REPO, event="pull_request", number=1):
    return {"id": number, "head_sha": sha, "event": event, "head_repository": {"full_name": repo}}


class AgentTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.state = Path(temporary.name)
        self.agent = AGENT.Agent(types.SimpleNamespace(
            repo=REPO, console="192.168.1.50", ssh_config="config", state=self.state, skip=[]))
        self.pulls, self.files, self.builds = {}, {}, [run("main", event="push")]
        self.pending, self.results = [], {}
        self.artifacts = [{"id": 7, "name": "ps4-drivers-merge", "expired": False}]
        self.statuses, self.comments, self.sessions = {}, [], []
        self.verdict, self.reason, self.blocked = "pass", "no new failure", None
        self.outcome = "finished"
        for patch in (mock.patch.object(AGENT.subprocess, "run", self.gh),
                      mock.patch.object(AGENT.SESSION, "run_session", self.run_session),
                      mock.patch.object(AGENT.SESSION.Session, "preflight", self.preflight)):
            patch.start()
            self.addCleanup(patch.stop)

    def preflight(self):
        if self.blocked:
            raise AGENT.SESSION.Blocked(self.blocked)

    def run_session(self, address, package, output, **options):
        self.assertEqual(package.read_bytes(), b"zip")
        (output / "02-gates-on").mkdir(parents=True, exist_ok=True)
        (output / "02-gates-on/ps4gpu.log").write_text(
            "boot fine\nGFX7 hang ``` of 192.168.1.50 at 00:11:22:33:44:55\n")
        self.sessions.append(options)
        program = {"name": "ps4d3d9test-x64", "outcome": self.outcome, "detail": "exit code 0",
                   "cases": {"one": "PASS"}, "lines": {}, "exit_code": 0}
        return {"verdict": self.verdict, "reason": self.reason, "console": "ready",
                "left_behind": self.verdict == "lost", "left_out": [], "compared": False,
                "scenarios": [{"name": base["name"], "verdict": self.verdict, "reason": "",
                               "programs": [program], "problems": [], "known": [], "findings": {},
                               "notes": []}
                              for base in AGENT.SESSION.BASE]}

    def gh(self, command, **options):
        self.assertEqual(command[:2], ["gh", "api"])
        path = command[2].removeprefix(f"repos/{REPO}/")
        fields = json.loads(options["input"]) if options["input"] else None
        if path.startswith("statuses/"):
            self.assertLessEqual(len(fields["description"]), 140)
            self.statuses.setdefault(path.split("/")[1], []).insert(0, fields)
            data = {}
        elif path.endswith("/comments"):
            self.comments.append((path, fields["body"]))
            data = {}
        elif path.endswith("/zip"):
            return subprocess.CompletedProcess(command, 0, b"zip", b"")
        elif path == "commits/main":
            data = {"sha": "main"}
        elif path.endswith("/status?per_page=100"):
            data = {"statuses": self.statuses.get(path.split("/")[1], [])[:1]}
        elif path.startswith("pulls/") and "/" not in path.removeprefix("pulls/"):
            data = self.pulls[int(path.split("/")[1])]
        elif path.startswith("pulls/"):
            data = [{"filename": name} for name in self.files[int(path.split("/")[1])]]
        elif path.startswith("compare/"):
            data = {"files": [{"filename": GPU_FILE}]}
        elif "/runs?" in path:
            data = {"workflow_runs": self.builds}
        elif path.startswith("actions/runs/"):
            data = {"artifacts": self.artifacts}
        else:
            raise AssertionError(path)
        return subprocess.CompletedProcess(command, 0, json.dumps(data).encode(), b"")

    def pull(self, number, sha, files, repo=REPO, chosen=True):
        self.pulls[number] = {"number": number, "head": {
            "sha": sha, "repo": {"full_name": repo} if repo else None}}
        self.files[number] = files
        if chosen:
            self.pending.append(number)

    def poll(self):
        self.agent.poll(self.pending, self.results)

    def last(self, sha):
        return self.statuses[sha][0]["state"]

    def with_baseline(self):
        self.pull(99, "docs-only", ["docs/a.md"])
        self.poll()
        self.assertEqual(self.last("main"), "success")
        self.assertEqual(json.loads((self.state / "baseline.json").read_text())["commit"], "main")
        self.poll()
        self.sessions.clear()

    def test_main_becomes_the_baseline_of_pull_requests(self):
        self.pull(1, "a", [GPU_FILE])
        self.builds.append(run("a"))
        self.poll()
        self.sessions.clear()
        self.poll()
        self.assertEqual(self.sessions[0]["baseline"]["gates-on"],
                         {"cases": {"ps4d3d9test-x64": {"one": "PASS"}}, "findings": []})
        self.assertEqual(self.sessions[0]["changed"], [GPU_FILE])
        self.assertEqual((self.last("a"), self.results, self.pending), ("success", {1: "success"}, []))
        self.assertEqual([path for path, _ in self.comments], ["issues/1/comments"])
        self.poll()
        self.assertEqual(len(self.sessions), 1, "a tested commit was tested again")

    def test_baseline_needs_finished_programs(self):
        self.verdict = "fail"
        self.pull(1, "a", [GPU_FILE])
        self.outcome = "fail"
        self.poll()
        self.assertFalse((self.state / "baseline.json").exists())
        self.statuses.clear()
        self.outcome = "finished"  # some cases failed
        self.poll()
        self.assertTrue((self.state / "baseline.json").exists())

    def test_baseline_without_scenarios_is_replaced(self):
        baseline = self.state / "baseline.json"
        old = json.dumps({"commit": "main", "programs": []})
        self.pull(1, "a", [GPU_FILE])
        for outcome, exists in (("finished", True), ("hang", False)):
            self.sessions.clear()
            baseline.write_text(old)
            self.statuses["main"] = [
                {"context": AGENT.CONTEXT, "state": "success", "description": "old"}]
            self.outcome = outcome
            self.poll()
            self.assertEqual(self.sessions[0]["baseline"], None)
            self.poll()
            self.assertEqual((len(self.sessions), baseline.exists()), (1, exists))

    def test_only_chosen_pull_requests_are_tested_and_tested_again(self):
        self.with_baseline()
        self.pull(1, "a", [GPU_FILE])
        self.pull(2, "b", [GPU_FILE], chosen=False)
        self.builds = [run("a"), run("b")]
        self.statuses["a"] = [{"context": AGENT.CONTEXT, "state": "failure", "description": "old"}]
        self.poll()
        self.poll()
        self.assertEqual((len(self.sessions), self.last("a")), (1, "success"))
        self.assertNotIn("b", self.statuses)

    def test_forks_are_never_tested(self):
        self.pull(1, "a", [GPU_FILE], "stranger/repo", chosen=False)
        self.pull(2, "b", [GPU_FILE], None, chosen=False)
        for number in (1, 2):
            with self.assertRaisesRegex(ValueError, "fork"):
                self.agent.pull(number)
        self.with_baseline()
        # The same commit in a pull request of the repository, but built for the fork.
        self.pending[:] = []
        self.pull(3, "c", [GPU_FILE])
        self.builds = [run("c", "stranger/repo")]
        self.poll()
        self.assertEqual((self.sessions, self.pending), ([], [3]))
        self.assertNotIn("c", self.statuses)

    def test_changes_without_a_driver_are_answered(self):
        self.with_baseline()
        self.pull(1, "docs", ["docs/a.md"])
        self.pull(2, "boot", ["boot/uefi/a.c"])
        self.poll()
        self.poll()
        self.assertEqual((self.last("docs"), self.last("boot"), self.sessions),
                         ("success", "error", []))
        self.assertEqual(self.results, {99: "success", 1: "success", 2: "error"})

    def test_new_tests_and_scenarios_are_tested(self):
        for path in ("tests/hardware/ps4ogltest/main.c",
                     "tests/hardware/ps4wined3d11test/default-tests.txt",
                     "tests/hardware/ps4-lan/scenarios/opengl.json"):
            self.assertTrue(AGENT.TESTED.match(path), path)
        self.assertFalse(AGENT.TESTED.match("tests/hardware/ps4-lan/console.py"))

    def test_comment_is_private_and_names_what_was_not_tested(self):
        self.with_baseline()
        self.pull(1, "a", [GPU_FILE, "integration/libernt/LIBERNT_REVISION"])
        self.builds = [run("a")]
        self.verdict, self.reason = "fail", "ssh: 192.168.1.50 refused"
        self.poll()
        body = self.comments[0][1]
        self.assertIn("**Not tested**, because only new boot media can activate it: "
                      "`integration/libernt`", body)
        self.assertIn("02-gates-on:\nGFX7 hang ''' of <console> at <address>", body)
        self.assertNotIn("boot fine", body)
        self.assertNotIn("192.168", body + json.dumps(self.statuses))
        self.assertEqual(self.last("a"), "failure")

    def test_console_that_is_off_is_reported_once(self):
        self.pull(1, "a", [GPU_FILE])
        self.blocked = "no answer"
        for _ in range(3):
            self.poll()
        self.assertEqual([item["state"] for item in self.statuses["main"]], ["pending"])
        self.assertEqual(self.pending, [1])
        self.blocked = None
        self.poll()
        self.assertEqual(self.last("main"), "success")

    def test_missing_build_and_package(self):
        self.with_baseline()
        self.pull(1, "a", [GPU_FILE])
        self.poll()
        self.assertNotIn("a", self.statuses)
        self.assertEqual(self.pending, [1])
        self.builds, self.artifacts = [run("a")], []
        self.poll()
        self.assertEqual((self.last("a"), self.pending), ("error", []))

    def test_driver_that_did_not_boot_is_replaced_first(self):
        self.with_baseline()
        self.pull(1, "a", [GPU_FILE])
        self.builds = [run("a")]
        self.verdict = "lost"
        self.poll()
        self.assertEqual(self.last("a"), "failure")
        self.pull(2, "b", [GPU_FILE])
        self.builds, self.verdict = [run("b")], "pass"
        console = AGENT.SESSION.CONSOLE.Console
        with mock.patch.object(console, "check_help", side_effect=ValueError("off")):
            self.poll()
        self.assertEqual(len(self.sessions), 1)
        with mock.patch.object(console, "check_help"), mock.patch.object(
                AGENT.SESSION, "restore_session", return_value="ready") as restore:
            self.poll()
        self.assertEqual(restore.call_args.args[1].name, "previous")
        self.assertEqual((len(self.sessions), self.last("b")), (2, "success"))


if __name__ == "__main__":
    unittest.main()
