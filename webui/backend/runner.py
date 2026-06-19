from __future__ import annotations

import asyncio
from dataclasses import dataclass
import os
from pathlib import Path
import shutil
import time


@dataclass(frozen=True)
class CommandPreset:
    argv: list[str]
    cwd: Path
    label: str


class PintosRunner:
    def __init__(self, project_root: Path):
        self.project_root = project_root.resolve()
        self.userprog_dir = self.project_root / "src" / "userprog"
        self.utils_dir = self.project_root / "src" / "utils"
        self.log_queue: asyncio.Queue[str] = asyncio.Queue(maxsize=1000)
        self.recent_logs: list[str] = []
        self.last_result: dict | None = None

    def environment_status(self) -> dict:
        env = self.command_env()
        tools = {tool: shutil.which(tool, path=env["PATH"]) for tool in ("make", "perl", "pintos", "qemu-system-i386", "qemu", "bochs")}
        problems = []
        if not self.userprog_dir.exists():
            problems.append("wrong working directory: src/userprog was not found")
        if not (self.userprog_dir / "Makefile").exists():
            problems.append("wrong working directory: src/userprog/Makefile was not found")
        if not (self.utils_dir / "pintos").exists():
            problems.append("wrong working directory: src/utils/pintos was not found")
        if tools["make"] is None:
            problems.append("missing make")
        if tools["perl"] is None:
            problems.append("missing perl")
        if tools["pintos"] is None:
            problems.append("missing pintos script")
        if tools["qemu-system-i386"] is None and tools["qemu"] is None and tools["bochs"] is None:
            problems.append("missing qemu/bochs")
        return {
            "project_root": str(self.project_root),
            "userprog_dir": str(self.userprog_dir),
            "tools": tools,
            "ok": not problems,
            "problems": problems,
            "last_result": self.last_result,
        }

    def command_env(self) -> dict[str, str]:
        env = os.environ.copy()
        env["PATH"] = f"{self.utils_dir}{os.pathsep}{env.get('PATH', '')}"
        return env

    async def publish(self, line: str) -> None:
        stamp = time.strftime("%H:%M:%S")
        item = f"[{stamp}] {line}"
        self.recent_logs.append(item)
        self.recent_logs = self.recent_logs[-500:]
        try:
            self.log_queue.put_nowait(item)
        except asyncio.QueueFull:
            _ = self.log_queue.get_nowait()
            self.log_queue.put_nowait(item)

    def preset(self, name: str, test: str | None = None) -> CommandPreset:
        if name == "build":
            return CommandPreset(["make"], self.userprog_dir, "Build userprog")
        if name == "clean":
            return CommandPreset(["make", "clean"], self.userprog_dir, "Clean userprog")
        if name == "run-all-tests":
            return CommandPreset(["make", "check"], self.userprog_dir, "Run all userprog tests")
        if name == "run-test":
            if not test or not self._is_safe_test_name(test):
                raise ValueError("invalid test name")
            return CommandPreset(["make", "check", f"TESTS={test}"], self.userprog_dir, f"Run {test}")
        raise ValueError("unknown command preset")

    async def run_preset(self, name: str, test: str | None = None) -> dict:
        if name == "run-test" and test is not None:
            self.clear_test_artifacts(test)
        elif name == "run-all-tests":
            self.clear_all_result_artifacts()
        preset = self.preset(name, test)
        return await self.run(preset)

    async def run_custom(self, command: str) -> dict:
        allowed = {
            "make": CommandPreset(["make"], self.userprog_dir, "make"),
            "make check": CommandPreset(["make", "check"], self.userprog_dir, "make check"),
            "make clean": CommandPreset(["make", "clean"], self.userprog_dir, "make clean"),
        }
        if command not in allowed:
            raise ValueError("command is not whitelisted")
        return await self.run(allowed[command])

    async def run(self, preset: CommandPreset) -> dict:
        if not preset.cwd.exists():
            raise FileNotFoundError(f"working directory not found: {preset.cwd}")
        started = time.monotonic()
        await self.publish(f"$ {' '.join(preset.argv)}")
        process = await asyncio.create_subprocess_exec(
            *preset.argv,
            cwd=preset.cwd,
            env=self.command_env(),
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.STDOUT,
        )
        output_lines: list[str] = []
        assert process.stdout is not None
        while True:
            raw = await process.stdout.readline()
            if not raw:
                break
            line = raw.decode(errors="replace").rstrip()
            output_lines.append(line)
            await self.publish(line)
        exit_code = await process.wait()
        duration = round(time.monotonic() - started, 2)
        await self.publish(f"exit={exit_code} duration={duration}s")
        result = {
            "label": preset.label,
            "command": preset.argv,
            "cwd": str(preset.cwd),
            "exit_code": exit_code,
            "duration": duration,
            "stdout": "\n".join(output_lines),
        }
        self.last_result = result
        return result

    def _is_safe_test_name(self, test: str) -> bool:
        if ".." in test or test.startswith("/") or "\\" in test:
            return False
        if not test.startswith("tests/userprog/"):
            return False
        return all(ch.isalnum() or ch in "/-_" for ch in test)

    def clear_test_artifacts(self, test: str) -> None:
        if not self._is_safe_test_name(test):
            return
        build_dir = self.userprog_dir / "build"
        for suffix in (".output", ".errors", ".result"):
            path = build_dir / f"{test}{suffix}"
            if path.exists():
                path.unlink()
        results = build_dir / "results"
        if results.exists():
            results.unlink()

    def clear_all_result_artifacts(self) -> None:
        build_dir = self.userprog_dir / "build"
        if not build_dir.exists():
            return
        for pattern in ("tests/userprog/**/*.output", "tests/userprog/**/*.errors", "tests/userprog/**/*.result"):
            for path in build_dir.glob(pattern):
                if path.is_file():
                    path.unlink()
        results = build_dir / "results"
        if results.exists():
            results.unlink()
