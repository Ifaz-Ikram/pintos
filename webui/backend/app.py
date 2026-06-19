from __future__ import annotations

import asyncio
from pathlib import Path

from fastapi import FastAPI, HTTPException, Query, WebSocket, WebSocketDisconnect
from fastapi.responses import FileResponse, PlainTextResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel

from parsers import discover_tests, parse_test_output
from runner import PintosRunner


BACKEND_DIR = Path(__file__).resolve().parent
WEBUI_DIR = BACKEND_DIR.parent
PROJECT_ROOT = WEBUI_DIR.parent
FRONTEND_DIR = WEBUI_DIR / "frontend"

app = FastAPI(title="Pintos Kernel Lab Web UI", version="1.0.0")
runner = PintosRunner(PROJECT_ROOT)


class TestRequest(BaseModel):
    test: str


class CommandRequest(BaseModel):
    command: str


def safe_project_path(raw_path: str) -> Path:
    candidate = (PROJECT_ROOT / raw_path).resolve()
    try:
        candidate.relative_to(PROJECT_ROOT)
    except ValueError as exc:
        raise HTTPException(status_code=403, detail="path traversal is blocked") from exc
    if not candidate.exists() or not candidate.is_file():
        raise HTTPException(status_code=404, detail="file not found")
    return candidate


@app.get("/api/status")
async def status():
    tests = discover_tests(PROJECT_ROOT)
    passed = len([test for test in tests if test["result"] == "PASS"])
    failed = len([test for test in tests if test["result"] == "FAIL"])
    return {
        **runner.environment_status(),
        "tests": {"total": len(tests), "passed": passed, "failed": failed, "not_run": len(tests) - passed - failed},
    }


@app.get("/api/tests")
async def tests():
    return {"tests": discover_tests(PROJECT_ROOT)}


@app.post("/api/build")
async def build():
    return await runner.run_preset("build")


@app.post("/api/clean")
async def clean():
    return await runner.run_preset("clean")


@app.post("/api/run-test")
async def run_test(payload: TestRequest):
    try:
        result = await runner.run_preset("run-test", payload.test)
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    result["tests"] = parse_test_output(result["stdout"])
    return result


@app.post("/api/run-all-tests")
async def run_all_tests():
    result = await runner.run_preset("run-all-tests")
    result["tests"] = parse_test_output(result["stdout"])
    return result


@app.post("/api/run-command")
async def run_command(payload: CommandRequest):
    try:
        return await runner.run_custom(payload.command)
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc


@app.get("/api/files")
async def files():
    roots = ["src", "DESIGN_DOC.md", "README.md", "userprog.tmpl"]
    tree = []
    for root in roots:
        path = PROJECT_ROOT / root
        if path.exists():
            tree.append(file_node(path))
    return {"root": str(PROJECT_ROOT), "files": tree}


def file_node(path: Path) -> dict:
    rel = str(path.relative_to(PROJECT_ROOT))
    if path.is_dir():
        children = []
        for child in sorted(path.iterdir(), key=lambda p: (not p.is_dir(), p.name.lower())):
            if child.name in {".git", "build"}:
                continue
            if child.is_dir() or child.suffix in {".c", ".h", ".S", ".lds", ".pm", ".tests", ".md", ".txt", ".tmpl", ".ck", ""}:
                children.append(file_node(child))
        return {"name": path.name, "path": rel, "type": "dir", "children": children}
    return {"name": path.name, "path": rel, "type": "file"}


@app.get("/api/file", response_class=PlainTextResponse)
async def file(path: str = Query(...)):
    target = safe_project_path(path)
    if target.stat().st_size > 512_000:
        raise HTTPException(status_code=413, detail="file is too large for the source viewer")
    return PlainTextResponse(target.read_text(errors="replace"))


@app.get("/api/design-doc", response_class=PlainTextResponse)
async def design_doc():
    target = PROJECT_ROOT / "DESIGN_DOC.md"
    if not target.exists():
        raise HTTPException(status_code=404, detail="DESIGN_DOC.md not found")
    return PlainTextResponse(target.read_text(errors="replace"))


@app.get("/api/logs/stream")
async def logs_stream():
    async def events():
        for line in runner.recent_logs[-100:]:
            yield f"data: {line}\n\n"
        while True:
            line = await runner.log_queue.get()
            yield f"data: {line}\n\n"

    from fastapi.responses import StreamingResponse

    return StreamingResponse(events(), media_type="text/event-stream")


@app.websocket("/ws/logs")
async def websocket_logs(websocket: WebSocket):
    await websocket.accept()
    for line in runner.recent_logs[-100:]:
        await websocket.send_text(line)
    try:
        while True:
            line = await runner.log_queue.get()
            await websocket.send_text(line)
    except WebSocketDisconnect:
        return


@app.get("/")
async def index():
    return FileResponse(FRONTEND_DIR / "index.html")


app.mount("/", StaticFiles(directory=FRONTEND_DIR, html=True), name="frontend")
