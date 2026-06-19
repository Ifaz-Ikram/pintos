const screens = [
  ["overview", "Overview"],
  ["build", "Build & Run"],
  ["tests", "Test Runner"],
  ["logs", "Terminal Logs"],
  ["source", "Source Explorer"],
  ["settings", "Settings"],
];

let state = { status: null, tests: [], logs: [], selectedTest: "" };

const $ = (id) => document.getElementById(id);
const api = async (path, options = {}) => {
  const res = await fetch(path, {
    headers: { "Content-Type": "application/json", ...(options.headers || {}) },
    ...options,
  });
  if (!res.ok) throw new Error((await res.text()) || res.statusText);
  const type = res.headers.get("content-type") || "";
  return type.includes("application/json") ? res.json() : res.text();
};

function initNav() {
  const nav = $("nav");
  nav.innerHTML = screens.map(([id, label]) => `<button class="nav-item ${id === "overview" ? "active" : ""}" data-screen="${id}">${label}</button>`).join("");
  nav.addEventListener("click", (event) => {
    const button = event.target.closest("button[data-screen]");
    if (button) showScreen(button.dataset.screen);
  });
}

function showScreen(id) {
  document.querySelectorAll(".screen").forEach((screen) => screen.classList.toggle("active", screen.id === id));
  document.querySelectorAll(".nav-item").forEach((item) => item.classList.toggle("active", item.dataset.screen === id));
  if (id === "source") loadFiles();
}

async function refresh() {
  state.status = await api("/api/status");
  state.tests = (await api("/api/tests")).tests;
  renderAll();
}

function renderAll() {
  const t = state.status.tests;
  $("build-status").textContent = state.status.last_result ? `Last exit ${state.status.last_result.exit_code}` : "Build Idle";
  $("test-status").textContent = t.passed || t.failed ? `Tests ${t.passed}/${t.total}` : "Tests Not Run";
  renderOverview();
  renderBuild();
  renderTests();
  renderLogs();
  renderSettings();
}

function renderOverview() {
  const s = state.status;
  $("overview").innerHTML = `
    <h1>Project 2 Workbench</h1>
    <div class="grid cols-3">
      <div class="panel"><h3>Test Inventory</h3><div class="metric">${s.tests.total}</div><p>Discovered from src/tests/userprog. Results remain empty until Pintos writes result files.</p></div>
      <div class="panel"><h3>Passing Results</h3><div class="metric pass">${s.tests.passed}</div><p>No results are fabricated by the UI.</p></div>
      <div class="panel"><h3>Environment</h3><div class="metric ${s.ok ? "pass" : "fail"}">${s.ok ? "READY" : "CHECK"}</div><p>${s.problems.length ? s.problems.join(", ") : "Required directories and tools were detected."}</p></div>
    </div>
    <div class="grid cols-2" style="margin-top:12px">
      <div class="panel"><h2>Implemented Areas</h2><p>Argument passing, setup_stack, system calls, file descriptors, exec/wait, child_status synchronization, user pointer validation, get_user/put_user, and process cleanup.</p></div>
      <div class="panel"><h2>Local Tool Boundary</h2><p>This UI shells out to safe Pintos command presets from src/userprog and reads project files. It does not modify kernel C code.</p></div>
    </div>
    <div class="panel expand"><h2>Quick Log</h2><pre class="terminal" id="overview-log">${escapeHtml(state.logs.slice(-30).join("\n"))}</pre></div>`;
}

function renderBuild() {
  $("build").innerHTML = `
    <h1>Build & Run</h1>
    <div class="panel">
      <div class="toolbar">
        <button class="primary" onclick="runAction('/api/build')">Build</button>
        <button onclick="runAction('/api/clean')">Clean</button>
        <button onclick="runAction('/api/run-command', {command: 'make check'})">Whitelisted make check</button>
      </div>
      <div class="kv"><span>Working directory</span><span>${state.status.userprog_dir}</span><span>Last result</span><span>${state.status.last_result ? `${state.status.last_result.exit_code} in ${state.status.last_result.duration}s` : "none"}</span></div>
    </div>
    <div class="panel expand"><h2>Live Output</h2><pre class="terminal" id="build-log">${escapeHtml(state.logs.slice(-120).join("\n"))}</pre></div>`;
}

function renderTests() {
  const options = state.tests.map((test) => `<option value="${test.name}">${test.name}</option>`).join("");
  const rows = state.tests.map((test) => `<tr><td>${test.name}</td><td>${test.category}</td><td class="${(test.result || "").toLowerCase()}">${test.result || "NOT RUN"}</td><td>${test.output_path || ""}</td></tr>`).join("");
  $("tests").innerHTML = `
    <h1>Test Runner</h1>
    <div class="panel expand">
      <div class="toolbar">
        <select id="test-select">${options}</select>
        <button class="primary" onclick="runSelectedTest()">Run Selected</button>
        <button onclick="runAction('/api/run-all-tests')">Run All Tests</button>
        <button onclick="refresh()">Refresh Results</button>
      </div>
      ${state.tests.length ? `<div style="flex:1; overflow:auto"><table><thead><tr><th>Test</th><th>Category</th><th>Result</th><th>Output</th></tr></thead><tbody>${rows}</tbody></table></div>` : `<div class="empty">No userprog tests discovered.</div>`}
    </div>`;
}

function renderLogs() {
  $("logs").innerHTML = `
    <h1>Terminal Logs</h1>
    <div class="toolbar">
      <button onclick="copyLogs()">Copy</button>
      <button onclick="downloadLogs()">Download</button>
      <button class="danger" onclick="clearLogs()">Clear</button>
    </div>
    <pre class="terminal" id="log-view">${escapeHtml(state.logs.join("\n"))}</pre>`;
}

function renderSettings() {
  const tools = state.status.tools;
  $("settings").innerHTML = `<h1>Settings</h1><div class="panel"><h2>Local Environment</h2><div class="kv">
    <span>Project root</span><span>${state.status.project_root}</span>
    <span>make</span><span>${tools.make || "missing"}</span>
    <span>perl</span><span>${tools.perl || "missing"}</span>
    <span>pintos</span><span>${tools.pintos || "missing"}</span>
    <span>qemu-system-i386</span><span>${tools["qemu-system-i386"] || "missing"}</span>
    <span>bochs</span><span>${tools.bochs || "missing"}</span>
    <span>Problems</span><span>${state.status.problems.join(", ") || "none"}</span>
  </div></div>`;
}

async function runAction(path, payload = null) {
  try {
    const result = await api(path, payload ? { method: "POST", body: JSON.stringify(payload) } : { method: "POST" });
    state.status.last_result = result;
    await refresh();
  } catch (error) {
    state.logs.push(`ERROR ${error.message}`);
    renderAll();
  }
}

function runSelectedTest() {
  const select = $("test-select");
  if (select && select.value) runAction("/api/run-test", { test: select.value });
}

async function loadFiles() {
  if ($("file-tree")) return;
  $("source").innerHTML = `<h1>Source Explorer</h1><div class="file-layout"><div class="tree" id="file-tree">Loading...</div><pre class="code" id="code-view">Select a file.</pre></div>`;
  const data = await api("/api/files");
  $("file-tree").innerHTML = data.files.map((node) => renderNode(node, 0)).join("");
  $("file-tree").addEventListener("click", async (event) => {
    const button = event.target.closest("button[data-path]");
    if (!button || button.dataset.type !== "file") return;
    $("code-view").textContent = await api(`/api/file?path=${encodeURIComponent(button.dataset.path)}`);
  });
}

function renderNode(node, depth) {
  const pad = `padding-left:${depth * 14 + 6}px`;
  if (node.type === "dir") {
    return `<button class="dir" style="${pad}" data-type="dir">${node.name}/</button>${node.children.map((child) => renderNode(child, depth + 1)).join("")}`;
  }
  return `<button class="file" style="${pad}" data-type="file" data-path="${node.path}">${node.name}</button>`;
}

function connectLogs() {
  const source = new EventSource("/api/logs/stream");
  source.onmessage = (event) => {
    state.logs.push(event.data);
    state.logs = state.logs.slice(-1000);
    const log = $("log-view");
    if (log) { log.textContent = state.logs.join("\n"); log.scrollTop = log.scrollHeight; }
    const buildLog = $("build-log");
    if (buildLog) { buildLog.textContent = state.logs.slice(-120).join("\n"); buildLog.scrollTop = buildLog.scrollHeight; }
    const overviewLog = $("overview-log");
    if (overviewLog) { overviewLog.textContent = state.logs.slice(-30).join("\n"); overviewLog.scrollTop = overviewLog.scrollHeight; }
  };
}

function copyLogs() { navigator.clipboard?.writeText(state.logs.join("\n")); }
function clearLogs() { state.logs = []; renderLogs(); }
function downloadLogs() {
  const blob = new Blob([state.logs.join("\n")], { type: "text/plain" });
  const link = document.createElement("a");
  link.href = URL.createObjectURL(blob);
  link.download = "pintos-webui.log";
  link.click();
  URL.revokeObjectURL(link.href);
}
function escapeHtml(value) {
  return String(value).replace(/[&<>"']/g, (ch) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#039;" }[ch]));
}

initNav();
connectLogs();
refresh().catch((error) => {
  $("overview").innerHTML = `<h1>Backend Error</h1><div class="panel"><p>${escapeHtml(error.message)}</p></div>`;
});
