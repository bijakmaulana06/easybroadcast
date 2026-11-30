import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import { existsSync, readdirSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { ContractValidator } from '../packages/contracts/dist/index.js';
import {
  ObsConnectionSupervisor,
  WindowsNamedPipeTransport,
  defaultTokenPath,
  readSessionToken,
} from '../services/companion/dist/index.js';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const schemasDir = join(root, 'packages', 'contracts', 'schemas');
const obsDir = 'C:\\Program Files\\obs-studio\\bin\\64bit';
const obsExe = join(obsDir, 'obs64.exe');
const obsLogsDir = join(process.env['APPDATA'] ?? '', 'obs-studio', 'logs');
const obsSentinelDir = join(process.env['APPDATA'] ?? '', 'obs-studio', '.sentinel');
const tokenPath = defaultTokenPath();

if (process.platform !== 'win32') {
  console.error('[obs-runtime] Windows-only verification.');
  process.exit(1);
}
if (!existsSync(obsExe)) {
  console.error(`[obs-runtime] OBS Studio not found at ${obsExe}`);
  process.exit(1);
}

function listEasyBroadcastPipes() {
  try {
    return readdirSync('\\\\.\\pipe\\').filter((n) => n.toLowerCase().includes('easybroadcast'));
  } catch {
    const out = execFileSync(
      'powershell.exe',
      [
        '-NoProfile',
        '-Command',
        "[System.IO.Directory]::GetFiles('\\\\.\\pipe\\', '*easybroadcast*') -join \"`n\"",
      ],
      { encoding: 'utf8' },
    ).trim();
    return out ? out.split(/\r?\n/).filter(Boolean) : [];
  }
}

function getRunningObsPids() {
  const out = execFileSync(
    'powershell.exe',
    [
      '-NoProfile',
      '-Command',
      "(Get-Process obs64 -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Id) -join ','",
    ],
    { encoding: 'utf8' },
  ).trim();
  return out
    ? out
        .split(',')
        .map((s) => Number(s.trim()))
        .filter(Boolean)
    : [];
}

function getSentinelFiles() {
  if (!existsSync(obsSentinelDir)) return [];
  return readdirSync(obsSentinelDir);
}

function getNewestLogFile() {
  if (!existsSync(obsLogsDir)) return null;
  const files = readdirSync(obsLogsDir)
    .filter((f) => f.endsWith('.txt'))
    .sort();
  return files.length > 0 ? join(obsLogsDir, files[files.length - 1]) : null;
}

function waitFor(fn, timeoutMs, label) {
  const start = Date.now();
  return new Promise((resolveWait, rejectWait) => {
    const tick = async () => {
      try {
        if (await fn()) return resolveWait();
      } catch {
        // retry until timeout
      }
      if (Date.now() - start > timeoutMs) {
        return rejectWait(new Error(`Timed out after ${timeoutMs} ms waiting for: ${label}`));
      }
      setTimeout(() => void tick(), 100);
    };
    void tick();
  });
}

function launchObs() {
  const beforeLog = getNewestLogFile();
  const child = spawn(obsExe, ['--disable-updater', '--disable-missing-files-check'], {
    cwd: obsDir,
    stdio: 'ignore',
    detached: false,
  });
  let exitInfo = null;
  const exitPromise = new Promise((res) => {
    child.once('exit', (code, signal) => {
      exitInfo = { code, signal };
      res(exitInfo);
    });
  });
  return { child, beforeLog, exitPromise, getExitInfo: () => exitInfo };
}

async function closeObsGracefully(proc) {
  const pid = proc.child.pid;
  assert.ok(pid, 'OBS PID must be defined');
  const deadline = Date.now() + 15_000;
  while (proc.getExitInfo() === null && Date.now() < deadline) {
    try {
      execFileSync(
        'powershell.exe',
        [
          '-NoProfile',
          '-Command',
          `$p = Get-Process -Id ${pid} -ErrorAction SilentlyContinue; if ($p) { [void]$p.CloseMainWindow() }`,
        ],
        { stdio: 'ignore' },
      );
    } catch {
      // ignore if process already exited
    }
    const raced = await Promise.race([
      proc.exitPromise,
      new Promise((r) => setTimeout(() => r(null), 1000)),
    ]);
    if (raced !== null) return raced;
  }
  throw new Error(`OBS (PID ${pid}) did not exit gracefully within 15s via CloseMainWindow`);
}

// Pre-flight checks
assert.deepEqual(
  getRunningObsPids(),
  [],
  'obs64.exe must not already be running before verification',
);
assert.deepEqual(
  getSentinelFiles(),
  [],
  'OBS .sentinel directory must be clean before verification',
);
assert.equal(
  existsSync(tokenPath),
  false,
  `Token file must not exist before OBS starts: ${tokenPath}`,
);
assert.deepEqual(
  listEasyBroadcastPipes(),
  [],
  'No easybroadcast Named Pipes should exist before OBS starts',
);
console.log('[obs-runtime] Pre-flight checks OK (no obs64, no sentinel, no token, 0 pipes)');

const validator = new ContractValidator(schemasDir);
const supervisor = new ObsConnectionSupervisor({
  transport: new WindowsNamedPipeTransport(),
  tokenPath,
  validator,
  baseBackoffMs: 250,
  maxBackoffMs: 1000,
});

const stateHistory = [];
supervisor.on('stateChange', (snap) => {
  stateHistory.push({ ts: new Date().toISOString(), ...snap });
});

let activeObs = null;

try {
  // Phase A: Companion offline behavior
  supervisor.start();
  await waitFor(
    () => supervisor.getStatusSnapshot().state === 'DISCONNECTED',
    5_000,
    'Companion DISCONNECTED while OBS offline',
  );
  const offlineSnap = supervisor.getStatusSnapshot();
  assert.equal(offlineSnap.reason, 'OBS_NOT_RUNNING');
  await assert.rejects(() => supervisor.ping(), { code: 'OBS_NOT_CONNECTED' });
  console.log(
    '[obs-runtime] Phase A OK: Companion DISCONNECTED (OBS_NOT_RUNNING), ping rejected with OBS_NOT_CONNECTED',
  );

  // Phase B: Launch OBS #1
  activeObs = launchObs();
  console.log(`[obs-runtime] Launched OBS #1 (PID ${activeObs.child.pid})`);
  await waitFor(
    () => supervisor.getStatusSnapshot().state === 'AUTHENTICATED',
    30_000,
    'Companion AUTHENTICATED with OBS #1',
  );
  await waitFor(
    async () => {
      const st = await supervisor.getPluginStatus();
      return st.frontendReady === true;
    },
    20_000,
    'OBS #1 frontendReady === true',
  );

  const tok1 = readSessionToken(tokenPath, validator);
  const pipes1 = listEasyBroadcastPipes();
  assert.ok(pipes1.length >= 1, 'Expected easybroadcast Named Pipe while OBS #1 is running');
  const ping1 = await supervisor.ping('obs-live-run-1');
  const svc1 = await supervisor.getObsServiceStatus();
  const plg1 = await supervisor.getPluginStatus();
  assert.equal(ping1.pong, true);
  assert.equal(ping1.echo, 'obs-live-run-1');
  assert.equal(svc1.mode, 'obs-plugin');
  assert.equal(svc1.authenticated, true);
  assert.equal(plg1.pluginLoaded, true);
  assert.equal(plg1.obsVersion, '32.1.2');
  assert.equal(plg1.frontendReady, true);
  assert.equal(plg1.ipcClientsConnected, 1);

  const log1 = getNewestLogFile();
  assert.ok(log1 && log1 !== activeObs.beforeLog, 'Expected new OBS log file for Run #1');
  console.log(
    `[obs-runtime] Phase B OK: OBS #1 loaded plugin (obsVersion=${plg1.obsVersion}, sessionId=${tok1.sessionId}, pipe=${tok1.pipeName}, pipes=${JSON.stringify(pipes1)}, log=${log1})`,
  );

  // Phase C: Graceful shutdown #1
  const exit1 = await closeObsGracefully(activeObs);
  activeObs = null;
  assert.equal(exit1.code, 0, `Expected OBS #1 exit code 0, got ${JSON.stringify(exit1)}`);
  await waitFor(
    () => supervisor.getStatusSnapshot().state !== 'AUTHENTICATED',
    5_000,
    'Companion leaves AUTHENTICATED after OBS #1 shutdown',
  );
  await assert.rejects(() => supervisor.ping(), { code: 'OBS_NOT_CONNECTED' });
  await waitFor(
    () => !existsSync(tokenPath) && listEasyBroadcastPipes().length === 0,
    5_000,
    'Token and pipe cleanup after OBS #1',
  );
  assert.deepEqual(getSentinelFiles(), [], 'OBS #1 shutdown should clear .sentinel');
  console.log(
    `[obs-runtime] Phase C OK: OBS #1 exited cleanly (code=0), token deleted, 0 pipes remain, Companion state=${supervisor.getStatusSnapshot().state}`,
  );

  // Phase D: Restart OBS #2 while same Companion supervisor is running
  activeObs = launchObs();
  console.log(`[obs-runtime] Launched OBS #2 (PID ${activeObs.child.pid})`);
  await waitFor(
    () => supervisor.getStatusSnapshot().state === 'AUTHENTICATED',
    30_000,
    'Companion re-AUTHENTICATED with OBS #2',
  );
  await waitFor(
    async () => {
      const st = await supervisor.getPluginStatus();
      return st.frontendReady === true;
    },
    20_000,
    'OBS #2 frontendReady === true',
  );

  const tok2 = readSessionToken(tokenPath, validator);
  assert.notEqual(tok2.sessionId, tok1.sessionId, 'OBS #2 must rotate sessionId');
  const ping2 = await supervisor.ping('obs-live-run-2');
  const plg2 = await supervisor.getPluginStatus();
  assert.equal(ping2.echo, 'obs-live-run-2');
  assert.equal(plg2.obsVersion, '32.1.2');
  assert.equal(plg2.frontendReady, true);
  const log2 = getNewestLogFile();
  assert.ok(log2 && log2 !== log1, 'Expected new OBS log file for Run #2');
  console.log(
    `[obs-runtime] Phase D1 OK: OBS #2 rotated sessionId (${tok2.sessionId}), Companion re-authenticated & verified (log=${log2})`,
  );

  // Final graceful shutdown #2
  const exit2 = await closeObsGracefully(activeObs);
  activeObs = null;
  assert.equal(exit2.code, 0, `Expected OBS #2 exit code 0, got ${JSON.stringify(exit2)}`);
  await waitFor(
    () => !existsSync(tokenPath) && listEasyBroadcastPipes().length === 0,
    5_000,
    'Token and pipe cleanup after OBS #2',
  );
  assert.deepEqual(getSentinelFiles(), [], 'OBS #2 shutdown should clear .sentinel');

  supervisor.stop();
  assert.equal(supervisor.getStatusSnapshot().state, 'STOPPED');
  console.log(
    '[obs-runtime] Phase D2 OK: OBS #2 exited cleanly (code=0), token deleted, 0 pipes, supervisor STOPPED',
  );
  console.log('[obs-runtime] STATE HISTORY:', JSON.stringify(stateHistory));
  console.log('[obs-runtime] ALL LIVE OBS 32.1.2 RUNTIME CHECKS PASSED');
} finally {
  if (activeObs && activeObs.getExitInfo() === null) {
    try {
      await closeObsGracefully(activeObs);
    } catch {
      activeObs.child.kill();
    }
  }
  supervisor.stop();
}
