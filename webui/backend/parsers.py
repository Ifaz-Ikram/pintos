from __future__ import annotations

from pathlib import Path
import re


RESULT_RE = re.compile(r"^(?P<status>pass|PASS|FAIL)\s+(?P<name>.+)$")


def category_for_test(name: str) -> str:
    if name.startswith("args-"):
        return "Argument Passing"
    if name.startswith(("sc-", "halt", "exit")):
        return "System Calls"
    if name.startswith(("exec-", "wait-", "multi-")):
        return "Process Control"
    if name.startswith(("create-", "open-", "close-", "read-", "write-", "rox-")):
        return "File Descriptors"
    if name.startswith(("bad-", "boundary")):
        return "Pointer Validation"
    return "User Programs"


def discover_tests(project_root: Path) -> list[dict]:
    tests_dir = project_root / "src" / "tests" / "userprog"
    build_dir = project_root / "src" / "userprog" / "build"
    tests: list[dict] = []
    if not tests_dir.exists():
        return tests

    for check_file in sorted(tests_dir.rglob("*.ck")):
        rel = check_file.relative_to(tests_dir)
        if rel.parts and rel.parts[0] == "no-vm":
            name = "tests/userprog/no-vm/" + check_file.stem
        else:
            name = "tests/userprog/" + check_file.stem
        result_path = build_dir / f"{name}.result"
        output_path = build_dir / f"{name}.output"
        tests.append(
            {
                "name": name,
                "short_name": check_file.stem,
                "category": category_for_test(check_file.stem),
                "result": parse_result_file(result_path),
                "result_path": str(result_path.relative_to(project_root)) if result_path.exists() else None,
                "output_path": str(output_path.relative_to(project_root)) if output_path.exists() else None,
            }
        )
    return tests


def parse_result_file(path: Path) -> str | None:
    if not path.exists():
        return None
    text = path.read_text(errors="replace").strip()
    if text.startswith("PASS") or text.startswith("pass"):
        return "PASS"
    if text.startswith("FAIL"):
        return "FAIL"
    return text or None


def parse_test_output(text: str) -> list[dict]:
    results = []
    for line in text.splitlines():
        match = RESULT_RE.match(line.strip())
        if match:
            name = match.group("name")
            short = name.split("/")[-1]
            results.append(
                {
                    "name": name,
                    "short_name": short,
                    "category": category_for_test(short),
                    "result": match.group("status").upper(),
                }
            )
    return results
