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
        self.pulls, self.files, self.builds = [], {}, [run("main", event="push")]
        self.artifacts = [{"id": 7, "name": "ps4-drivers-merge", "expired": False}]
        self.statuses, self.comments, self.sessions = {}, [], []
        self.verdict, self.reason, self.blocked = "pass", "no new failure", None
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
        output.mkdir()
        (output / "gpu-after-tests.log").write_text(
            "boot fine\nGFX7 hang ``` of 192.168.1.50 at 00:11:22:33:44:55\n")
        self.sessions.append(options)
        program = {"name": "ps4d3d9test-x64", "outcome": "finished", "detail": "exit code 0",
                   "cases": {"one": "PASS"}, "failures": {}, "exit_code": 0}
        return {"verdict": self.verdict, "reason": self.reason, "console": "ready", "known": [],
                "programs": [] if self.verdict == "lost" else [program], "problems": [],
                "left_out": [], "compared": False}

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
        elif path.startswith("pulls?"):
            data = self.pulls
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

    def pull(self, number, sha, files, repo=REPO):
        self.pulls.append({"number": number, "head": {
            "sha": sha, "repo": {"full_name": repo} if repo else None}})
        self.files[number] = files

    def last(self, sha):
        return self.statuses[sha][0]["state"]

    def with_baseline(self):
        self.agent.poll()
        self.assertEqual(self.last("main"), "success")
        self.assertEqual(json.loads((self.state / "baseline.json").read_text())["commit"], "main")
        self.sessions.clear()

    def test_main_becomes_the_baseline_of_pull_requests(self):
        self.pull(1, "a", [GPU_FILE])
        self.builds.append(run("a"))
        self.with_baseline()
        self.agent.poll()
        self.assertEqual(self.sessions[0]["baseline"], {"ps4d3d9test-x64": {"one": "PASS"}})
        self.assertEqual(self.last("a"), "success")
        self.assertEqual([path for path, _ in self.comments], ["issues/1/comments"])
        self.agent.poll()
        self.assertEqual(len(self.sessions), 1, "a tested commit was tested again")

    def test_forks_are_never_tested(self):
        self.with_baseline()
        self.pull(1, "a", [GPU_FILE], "stranger/repo")
        self.pull(2, "b", [GPU_FILE], None)
        # The same commit in a pull request of the repository, but built for the fork.
        self.pull(3, "c", [GPU_FILE])
        self.builds = [run("a"), run("b"), run("c", "stranger/repo")]
        self.agent.poll()
        self.assertEqual((self.sessions, set(self.statuses)), ([], {"main"}))

    def test_changes_without_a_driver_are_answered(self):
        self.with_baseline()
        self.pull(1, "docs", ["docs/a.md"])
        self.pull(2, "boot", ["boot/uefi/a.c"])
        self.agent.poll()
        self.assertEqual((self.last("docs"), self.last("boot"), self.sessions),
                         ("success", "error", []))

    def test_comment_is_private_and_names_what_was_not_tested(self):
        self.with_baseline()
        self.pull(1, "a", [GPU_FILE, "integration/libernt/LIBERNT_REVISION"])
        self.builds = [run("a")]
        self.verdict, self.reason = "fail", "ssh: 192.168.1.50 refused"
        self.agent.poll()
        body = self.comments[0][1]
        self.assertIn("**Not tested**, because only new boot media can activate it: "
                      "`integration/libernt`", body)
        self.assertIn("GFX7 hang ''' of <console> at <address>", body)
        self.assertNotIn("boot fine", body)
        self.assertNotIn("192.168", body + json.dumps(self.statuses))
        self.assertEqual(self.last("a"), "failure")

    def test_console_that_is_off_is_reported_once(self):
        self.blocked = "no answer"
        for _ in range(3):
            self.agent.poll()
        self.assertEqual([item["state"] for item in self.statuses["main"]], ["pending"])
        self.blocked = None
        self.agent.poll()
        self.assertEqual(self.last("main"), "success")

    def test_missing_build_and_package(self):
        self.with_baseline()
        self.pull(1, "a", [GPU_FILE])
        self.agent.poll()
        self.assertNotIn("a", self.statuses)
        self.builds, self.artifacts = [run("a")], []
        self.agent.poll()
        self.assertEqual(self.last("a"), "error")

    def test_driver_that_did_not_boot_is_replaced_first(self):
        self.with_baseline()
        self.pull(1, "a", [GPU_FILE])
        self.builds = [run("a")]
        self.verdict = "lost"
        self.agent.poll()
        self.assertEqual(self.last("a"), "failure")
        self.pull(2, "b", [GPU_FILE])
        self.builds, self.verdict = [run("b")], "pass"
        console = AGENT.SESSION.CONSOLE.Console
        with mock.patch.object(console, "check_help", side_effect=ValueError("off")):
            self.agent.poll()
        self.assertEqual(len(self.sessions), 1)
        with mock.patch.object(console, "check_help"), mock.patch.object(
                AGENT.SESSION, "restore_session", return_value="ready") as restore:
            self.agent.poll()
        self.assertEqual(restore.call_args.args[1].name, "previous")
        self.assertEqual((len(self.sessions), self.last("b")), (2, "success"))


if __name__ == "__main__":
    unittest.main()
