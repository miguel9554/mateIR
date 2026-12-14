#!/usr/bin/env python3
"""Exercise Mate's local installer using dummy releases in a disposable home."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


INSTALLER = Path(__file__).resolve().parents[1] / "scripts/mate-use"


class InstallTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name)
        self.home = self.work / "home"
        self.home.mkdir()
        self.bin = self.home / ".local/bin"
        self.manager = self.bin / "mate-use"
        self.store = self.home / ".local/opt/mate"
        self.skill = self.home / ".agents/skills/mateq"
        self.claude_skill = self.home / ".claude/skills/mateq"
        self.env = {**os.environ, "HOME": str(self.home)}

    def make_release(self, version, *, name=None, broken=False):
        package = self.work / (name or version)
        (package / "bin").mkdir(parents=True)
        (package / "skills/mateq").mkdir(parents=True)
        metadata = json.dumps({"version": version})
        (package / "manifest.json").write_text(metadata, encoding="utf-8")
        (package / "skills/mateq/SKILL.md").write_text(version, encoding="utf-8")
        shutil.copy2(INSTALLER, package / "mate-use")
        for tool in ("mate", "mateq"):
            path = package / "bin" / tool
            body = "exit 42" if broken and tool == "mateq" else f"echo {tool} {version}"
            path.write_text(f"#!/bin/sh\n{body}\n", encoding="utf-8")
            path.chmod(0o755)
        return package

    def command(self, executable, *arguments, expected=0):
        result = subprocess.run(
            [executable, *arguments], cwd=self.work, env=self.env,
            capture_output=True, text=True, timeout=10,
        )
        self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
        return result.stdout + result.stderr

    def assert_active(self, version):
        self.assertEqual((self.store / "current").readlink(), Path("versions") / version)
        for tool in ("mate", "mateq"):
            self.assertEqual(self.command(self.bin / tool, "--version").strip(), f"{tool} {version}")
        for skill in (self.skill, self.claude_skill):
            self.assertEqual(skill.readlink(), self.store / "current/skills/mateq")
            self.assertEqual((skill / "SKILL.md").read_text(encoding="utf-8"), version)

    def test_upgrade_rollback_and_uninstall(self):
        first = self.make_release("0.0.1")
        second = self.make_release("0.0.2")
        self.command(first / "mate-use", "install")
        self.command(first / "mate-use", "install")
        self.assert_active("0.0.1")
        self.command(second / "mate-use", "install")
        self.assert_active("0.0.2")
        self.assertIn("* 0.0.2", self.command(self.manager, "list"))
        self.assertIn("activate another", self.command(self.manager, "uninstall", "0.0.2", expected=1))
        self.command(self.manager, "0.0.1")
        self.assert_active("0.0.1")
        self.command(self.manager, "uninstall", "0.0.2")
        self.assertFalse((self.store / "versions/0.0.2").exists())
        self.command(self.manager, "uninstall", "0.0.1")
        for path in (
            self.manager, self.bin / "mate", self.bin / "mateq",
            self.skill, self.claude_skill, self.store / "current",
        ):
            self.assertFalse(path.exists() or path.is_symlink())
        self.assertIn("No Mate releases", self.command(first / "mate-use", "list"))

    def test_unmanaged_path(self):
        package = self.make_release("0.0.1")
        self.skill.mkdir(parents=True)
        existing = self.skill / "SKILL.md"
        existing.write_text("existing skill", encoding="utf-8")
        self.assertIn("unmanaged path", self.command(package / "mate-use", "install", expected=1))
        self.assertEqual(existing.read_text(encoding="utf-8"), "existing skill")
        self.assertFalse((self.bin / "mate").exists())
        self.assertFalse((self.store / "versions/0.0.1").exists())

    def test_same_version_collision_and_invalid_version(self):
        first = self.make_release("0.0.1")
        conflicting = self.make_release("0.0.1", name="conflicting")
        (conflicting / "skills/mateq/SKILL.md").write_text("different", encoding="utf-8")
        self.command(first / "mate-use", "install")
        self.assertIn("different files", self.command(conflicting / "mate-use", "install", expected=1))
        self.assertIn("invalid release version", self.command(self.manager, "uninstall", "../other", expected=1))
        self.assert_active("0.0.1")

    def test_accepts_existing_claude_link(self):
        package = self.make_release("0.0.2")
        self.claude_skill.parent.mkdir(parents=True)
        self.claude_skill.symlink_to(self.store / "current/skills/mateq")
        self.command(package / "mate-use", "install")
        self.assert_active("0.0.2")
        self.command(self.manager, "uninstall", "0.0.2")
        self.assertFalse(self.claude_skill.is_symlink())

    def test_unmanaged_claude_link(self):
        first = self.make_release("0.0.1")
        second = self.make_release("0.0.2")
        self.command(first / "mate-use", "install")
        self.claude_skill.unlink()
        unrelated = self.work / "unrelated"
        self.claude_skill.symlink_to(unrelated)
        message = self.command(second / "mate-use", "install", expected=1)
        self.assertIn(f"unmanaged path {self.claude_skill}", message)
        self.assertEqual(self.claude_skill.readlink(), unrelated)
        self.assertEqual((self.store / "current").readlink(), Path("versions/0.0.1"))
        self.assertFalse((self.store / "versions/0.0.2").exists())

    def test_failed_runtime_check_preserves_active_release(self):
        first = self.make_release("0.0.1")
        broken = self.make_release("0.0.2-rc.1", broken=True)
        self.command(first / "mate-use", "install")
        self.assertIn("mateq --version failed", self.command(broken / "mate-use", "install", expected=1))
        self.assert_active("0.0.1")
        self.assertFalse((self.store / "versions/0.0.2-rc.1").exists())

    def test_reporting_error_preserves_switched_release(self):
        first = self.make_release("0.0.1")
        second = self.make_release("0.0.2")
        self.command(first / "mate-use", "install")
        with open("/dev/full", "wb") as full:
            result = subprocess.run(
                [second / "mate-use", "install"], cwd=self.work,
                env={**self.env, "PYTHONUNBUFFERED": "1"},
                stdout=full, stderr=subprocess.PIPE, text=True, timeout=10,
            )
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("No space left on device", result.stderr)
        self.assert_active("0.0.2")


if __name__ == "__main__":
    unittest.main()
