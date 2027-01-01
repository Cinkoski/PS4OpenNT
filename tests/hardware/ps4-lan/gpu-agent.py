#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Test the GPU drivers of chosen pull requests on the PS4 in this network.

Runs on a PC next to the console. For each pull request given with --pr it waits for the
"Boot image" workflow, downloads the driver package with the gh tool, runs gpu-session.py,
reports a commit status and a comment, and exits. The scenarios come from the tested commit. It
tests main first when the baseline is missing or old. Only branches of the repository itself are
tested, never those of forks. No code of a pull request runs on the PC. See docs/testing/gpu-automation.md.
"""

import argparse
import datetime
import importlib.util
import json
from pathlib import Path
import re
import subprocess
import time
import zipfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SPEC = importlib.util.spec_from_file_location("gpu_session", HERE / "gpu-session.py")
SESSION = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(SESSION)
require = SESSION.require
describe = SESSION.describe

CONTEXT = "PS4 GPU tests"
WORKFLOW = "boot-image.yml"
ARTIFACT = "ps4-drivers-"
STATES = {"pass": "success", "fail": "failure", "hang": "failure", "lost": "failure",
          "error": "error"}
# Changes that reach the drivers or tests of a session ...
TESTED = re.compile(r"drivers/(gpu|icc)/|sdk/|cmake/|package/|tests/hardware/ps4[a-z0-9]+test/|"
                    + re.escape(SESSION.SCENARIOS + "/"))
# ... and those that only new media can bring to a console.
MEDIA = ("boot/", "platform/", "integration/", "drivers/")
GPU_LOG = re.compile(r"hang|fail|error|timeout|bugcheck|fault|case=", re.I)
FAILURES = (*SESSION.FAILURES, KeyError, zipfile.BadZipFile)


class Agent:
    def __init__(self, args):
        self.args = args
        self.api = f"repos/{args.repo}"
        self.baseline = args.state / "baseline.json"
        self.restore = args.state / "restore.txt"

    # ---- GitHub

    def gh(self, path, fields=None):
        command = ["gh", "api", f"{self.api}/{path}"]
        if fields is not None:
            command += ["--method", "POST", "--input", "-"]
        result = subprocess.run(command, input=json.dumps(fields).encode() if fields else None,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=1800)
        require(result.returncode == 0, f"gh api {path}: "
                + result.stderr.decode(errors="replace").strip())
        return result.stdout

    def get(self, path):
        return json.loads(self.gh(path))

    def public(self, text):
        """Remove what describes this network and PC, because the repository is public."""
        text = text.replace(self.args.console, "<console>")
        for home in {str(Path.home()), Path.home().as_posix()}:
            text = text.replace(home, "~")
        return re.sub(r"\b\d{1,3}(?:\.\d{1,3}){3}\b|\b[0-9A-Fa-f]{2}(?:[:-][0-9A-Fa-f]{2}){5}\b",
                      "<address>", text)

    def status(self, sha):
        """Return (state, description) of our newest status on a commit."""
        for item in self.get(f"commits/{sha}/status?per_page=100")["statuses"]:
            if item["context"] == CONTEXT:
                return item["state"], item["description"]
        return None, None

    def report(self, sha, state, text):
        # GitHub accepts 140 characters.
        text = self.public(" ".join(text.split()))[:140]
        if self.status(sha) != (state, text):
            self.gh(f"statuses/{sha}", {"state": state, "context": CONTEXT, "description": text})

    # ---- what to test

    def pull(self, number):
        """Return the pull request, which has to be a branch of this repository."""
        pull = self.get(f"pulls/{number}")
        # A fork's branch is code of a stranger. The repository of a deleted fork is null.
        require((pull["head"]["repo"] or {}).get("full_name") == self.args.repo,
                f"pull request {number} comes from a fork and is never tested")
        return pull

    def outdated(self):
        """Tell if the baseline is from a version of this tool without scenarios."""
        return self.baseline.is_file() and "scenarios" not in json.loads(
            self.baseline.read_text(encoding="utf-8"))

    def old_baseline(self):
        """Return (commit, changed files) if main has to be tested first, else None."""
        head = self.get("commits/main")["sha"]
        changed = []
        if self.outdated():
            return head, changed
        if self.baseline.is_file():
            tested = json.loads(self.baseline.read_text(encoding="utf-8"))["commit"]
            changed = [] if tested == head else self.changes(f"compare/{tested}...{head}")
            if not any(TESTED.match(path) for path in changed):
                return None
        # A result that main already has is not repeated.
        if self.status(head)[0] not in (None, "pending"):
            return None
        return head, changed

    def changes(self, path):
        data = self.get(path)
        files = data["files"] if isinstance(data, dict) else data
        # A full page may be only a part; then assume that the drivers are in the rest.
        return [item["filename"] for item in files] + ["drivers/gpu/"] * (len(files) >= 100)

    def package(self, sha):
        """Return the artifact of a finished build of this commit, None if there is no build."""
        runs = self.get(f"actions/workflows/{WORKFLOW}/runs?head_sha={sha}&status=success")
        for run in runs["workflow_runs"]:
            if (run["head_sha"] == sha and run["event"] in ("pull_request", "push")
                    and (run["head_repository"] or {}).get("full_name") == self.args.repo):
                artifacts = self.get(f"actions/runs/{run['id']}/artifacts?per_page=100")
                for artifact in artifacts["artifacts"]:
                    if artifact["name"].startswith(ARTIFACT) and not artifact["expired"]:
                        return artifact["id"]
                return False
        return None

    # ---- testing

    def test(self, sha, number, changed):
        """Return the reported state, None without a build, "wait" without a console."""
        if number and not any(TESTED.match(path) for path in changed):
            media = [path for path in changed if path.startswith(MEDIA)]
            if media:
                self.report(sha, "error", "Not tested: these changes need new boot media")
                return "error"
            self.report(sha, "success", "Not needed: no change to the GPU drivers")
            return "success"
        artifact = self.package(sha)
        if artifact is None:
            print(f"waiting for the image build of {sha}", flush=True)
            return None
        if artifact is False:
            self.report(sha, "error", "Not tested: the build has no driver package, or it expired")
            return "error"

        # Before the download, so that a console that is off costs one SSH attempt per poll.
        console = SESSION.CONSOLE.Console(self.args.console, self.args.ssh_config)
        try:
            SESSION.Session(console, {}, self.args.state).preflight()
        except SESSION.Blocked as error:
            self.report(sha, "pending", f"Waiting for the console: {error}")
            print(f"waiting for the console: {error}", flush=True)
            return "wait"
        name = f"{datetime.datetime.now():%Y%m%d-%H%M%S}-{sha[:12]}"
        output = self.args.state / "sessions" / name
        output.parent.mkdir(parents=True, exist_ok=True)
        package = output.with_suffix(".zip")
        package.write_bytes(self.gh(f"actions/artifacts/{artifact}/zip"))
        self.report(sha, "pending", "Testing on the console")
        print(f"testing {sha} in {output}", flush=True)
        baseline = None
        if self.baseline.is_file() and not self.outdated():
            baseline = SESSION.read_baseline(self.baseline)
        try:
            result = SESSION.run_session(
                self.args.console, package, output, ssh_config=self.args.ssh_config,
                baseline=baseline, skip=self.args.skip, changed=changed if number else None)
        except FAILURES as error:
            self.report(sha, "error", f"Not tested: {describe(error)}")
            return "error"
        finally:
            package.unlink()
        print(SESSION.summary(result), end="", flush=True)
        if result["verdict"] == "blocked":
            self.report(sha, "pending", f"Waiting for the console: {result['reason']}")
            return "wait"
        if result["left_behind"]:
            self.restore.write_text(str(output / "previous"), encoding="utf-8")
        self.report(sha, STATES[result["verdict"]], result["reason"])
        if number:
            self.gh(f"issues/{number}/comments", {"body": self.comment(sha, result, changed, output)})
        elif all(scenario["verdict"] in ("pass", "fail") and
                 all(program["outcome"] == "finished" for program in scenario["programs"])
                 for scenario in result["scenarios"]
                 if scenario["name"] in [base["name"] for base in SESSION.BASE]):
            self.baseline.write_text(json.dumps({**result, "commit": sha}, indent=2) + "\n",
                                     encoding="utf-8")
        return STATES[result["verdict"]]

    def comment(self, sha, result, changed, output):
        # The logs are in the order of the scenarios. Those that failed tell more.
        failed = {f"{number:02}" for number, scenario in enumerate(result["scenarios"], 1)
                  if scenario["verdict"] not in ("pass", "not run")}
        logs = sorted(output.rglob("ps4gpu.log"))
        logs = [log for log in logs
                if log.relative_to(output).parts[0].split("-")[0] in failed] or logs[-1:]
        evidence = []
        for log in logs[:5]:
            lines = [line[:300] for line in log.read_text(
                encoding="utf-8", errors="replace").splitlines() if GPU_LOG.search(line)]
            if lines:
                evidence += [f"{log.relative_to(output).parent.as_posix()}:", *lines[-20:], ""]
        parts = [f"**PS4 GPU tests: {result['verdict']}** for {sha}, merged into its base.", "",
                 self.fence(SESSION.summary(result)[:20000])]
        media = sorted({"/".join(path.split("/")[:2]) for path in changed
                        if path.startswith(MEDIA) and not TESTED.match(path)})
        if media:
            parts += ["", "**Not tested**, because only new boot media can activate it: "
                      + ", ".join(f"`{path}`" for path in media)]
        if evidence:
            parts += ["", "<details><summary>Lines of ps4gpu.log</summary>", "",
                      self.fence("\n".join(evidence)), "", "</details>"]
        parts += ["", f"The complete logs are on the test PC in `{output.name}`."]
        return "\n".join(parts)

    def fence(self, text):
        return "```text\n" + self.public(text).replace("```", "'''").rstrip() + "\n```"

    def bring_back_drivers(self):
        """After a driver that did not boot, install the previous ones as soon as SSH answers."""
        if not self.restore.is_file():
            return True
        previous = Path(self.restore.read_text(encoding="utf-8"))
        output = previous.parent / f"restore-{datetime.datetime.now():%Y%m%d-%H%M%S}"
        try:
            SESSION.CONSOLE.Console(self.args.console, self.args.ssh_config).check_help()
        except FAILURES:
            print("waiting for a start of the console by hand", flush=True)
            return False
        state = SESSION.restore_session(self.args.console, previous, output,
                                        ssh_config=self.args.ssh_config)
        # Queued files also come back, with the next start by hand.
        self.restore.unlink()
        print(f"previous drivers: {state}", flush=True)
        return state.startswith("ready")

    def poll(self, pending, results):
        """Run at most one test. Move a finished pull request from pending to results."""
        if not self.bring_back_drivers() or not pending:
            return
        main = self.old_baseline()
        state = self.test(main[0], None, main[1]) if main else None
        if state is not None:
            if state != "wait" and self.outdated():
                self.baseline.unlink()  # main gave no new one; do not test it forever
            return
        for number in pending:
            state = self.test(self.pull(number)["head"]["sha"], number,
                              self.changes(f"pulls/{number}/files?per_page=100"))
            if state is None:
                continue
            if state != "wait":
                results[number] = state
                pending.remove(number)
            return


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--console", required=True, help="PS4 IPv4 address")
    parser.add_argument("--pr", required=True, type=int, action="append", metavar="NUMBER",
                        help="pull request to test; repeatable")
    parser.add_argument("--repo", default="Cinkoski/PS4OpenNT", help="default: %(default)s")
    parser.add_argument("--ssh-config", type=Path,
                        default=Path("~/.ssh/ps4-libernt/build-config").expanduser())
    parser.add_argument("--state", type=Path, default=ROOT / "out/gpu-agent",
                        help="folder for the baseline and the logs")
    parser.add_argument("--skip", action="append", default=[], metavar="CASE",
                        help="leave out a case, suite or prefix* of "
                             + " or ".join(SESSION.LAST) + "; repeatable")
    parser.add_argument("--interval", type=int, default=120,
                        help="seconds between looks at a missing build or console")
    args = parser.parse_args()
    args.state = args.state.resolve()
    args.state.mkdir(parents=True, exist_ok=True)
    agent = Agent(args)
    pending, results = list(dict.fromkeys(args.pr)), {}
    for number in pending:
        agent.pull(number)  # a wrong number or a fork ends here
    while True:
        try:
            agent.poll(pending, results)
        except FAILURES as error:
            print(f"error: {describe(error)}", flush=True)
        # A driver that did not boot still has to be replaced.
        if not pending and not agent.restore.is_file():
            break
        time.sleep(args.interval)
    for number, state in results.items():
        print(f"pull request {number}: {state}")
    if any(state != "success" for state in results.values()):
        raise SystemExit(1)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        raise SystemExit("interrupted")
    except FAILURES as error:
        raise SystemExit(f"error: {describe(error)}")
