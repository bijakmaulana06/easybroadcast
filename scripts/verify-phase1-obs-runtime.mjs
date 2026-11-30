import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import {
  copyFileSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  readdirSync,
  rmSync,
  statSync,
  writeFileSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { ContractValidator } from '@easybroadcast/contracts';
import {
  ObsConnectionSupervisor,
  WindowsNamedPipeTransport,
  createProductionRuntime,
  defaultTokenPath,
} from '../services/companion/dist/index.js';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const schemasDir = join(root, 'packages', 'contracts', 'schemas');
const obsDir = 'C:\\Program Files\\obs-studio\\bin\\64bit';
const obsExe = join(obsDir, 'obs64.exe');
const appDataObs = join(process.env['APPDATA'] ?? '', 'obs-studio');
const obsLogsDir = join(appDataObs, 'logs');
const obsSentinelDir = join(appDataObs, '.sentinel');
const tokenPath = defaultTokenPath();

const TEST_PROFILE = 'EasyBroadcastPhase1Test';
const TEST_COLLECTION = 'EasyBroadcastPhase1Test';
const profileDir = join(appDataObs, 'basic', 'profiles', TEST_PROFILE);
const sceneFile = join(appDataObs, 'basic', 'scenes', `${TEST_COLLECTION}.json`);
const sceneFileBak = `${sceneFile}.bak`;
const globalIni = join(appDataObs, 'global.ini');
const userIni = join(appDataObs, 'user.ini');

if (process.platform !== 'win32') {
  console.error('[obs-p1] Windows-only verification.');
  process.exit(1);
}
if (!existsSync(obsExe)) {
  console.error(`[obs-p1] OBS Studio not found at ${obsExe}`);
  process.exit(1);
}

function listEasyBroadcastPipes() {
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

async function waitFor(fn, timeoutMs, label) {
  const start = Date.now();
  while (true) {
    try {
      if (await fn()) return;
    } catch {
      // retry
    }
    if (Date.now() - start > timeoutMs) {
      throw new Error(`Timed out after ${timeoutMs} ms waiting for: ${label}`);
    }
    await new Promise((r) => setTimeout(r, 150));
  }
}

async function closeObsGracefully(child, exitPromise) {
  const pid = child.pid;
  assert.ok(pid);
  const psScript = `
Add-Type -TypeDefinition @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class WinCloseHelper {
  public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc lpEnumFunc, IntPtr lParam);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);
  [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr hWnd);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr hWnd, StringBuilder lpString, int nMaxCount);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);
  public static void ClosePidWindows(uint targetPid) {
    var obsMain = IntPtr.Zero;
    var allTitles = new System.Collections.Generic.List<string>();
    var otherDialogs = new System.Collections.Generic.List<IntPtr>();
    EnumWindows((hWnd, lParam) => {
      uint p = 0;
      GetWindowThreadProcessId(hWnd, out p);
      if (p == targetPid && IsWindowVisible(hWnd)) {
        var sb = new StringBuilder(256);
        GetWindowText(hWnd, sb, sb.Capacity);
        string title = sb.ToString();
        var cls = new StringBuilder(256);
        GetClassName(hWnd, cls, cls.Capacity);
        if (title.Length > 0) {
          allTitles.Add(cls.ToString() + "(en=" + IsWindowEnabled(hWnd) + "):" + title);
        }
        if (title.StartsWith("OBS 32.")) {
          obsMain = hWnd;
        } else if (title.Length > 0 && cls.ToString().StartsWith("Qt")) {
          otherDialogs.Add(hWnd);
        }
      }
      return true;
    }, IntPtr.Zero);
    Console.WriteLine("WINDOWS|" + string.Join(";", allTitles));
    if (obsMain != IntPtr.Zero && !IsWindowEnabled(obsMain)) {
      foreach (var d in otherDialogs) {
        PostMessage(d, 0x0010, IntPtr.Zero, IntPtr.Zero);
      }
      return;
    }
    if (obsMain != IntPtr.Zero) {
      Console.WriteLine("CLOSED_ENABLED_MAIN");
      PostMessage(obsMain, 0x0010, IntPtr.Zero, IntPtr.Zero);
    }
  }
}
"@
[WinCloseHelper]::ClosePidWindows(${pid})
`;
  const deadline = Date.now() + 25_000;
  while (Date.now() < deadline) {
    let waitMs = 1500;
    try {
      const out = execFileSync('powershell.exe', ['-NoProfile', '-Command', psScript], {
        encoding: 'utf8',
      }).trim();
      if (out) {
        console.log('[obs-p1] WinCloseHelper:', out);
        if (out.includes('CLOSED_ENABLED_MAIN')) {
          waitMs = 10_000;
        }
      }
    } catch {
      // ignore
    }
    const raced = await Promise.race([
      exitPromise,
      new Promise((r) => setTimeout(() => r(null), waitMs)),
    ]);
    if (raced !== null) return raced;
  }
  throw new Error(`OBS (PID ${pid}) did not exit gracefully within 20s`);
}

// Pre-flight checks
assert.deepEqual(getRunningObsPids(), [], 'obs64.exe must not already be running');
assert.deepEqual(getSentinelFiles(), [], '.sentinel must be clean');
assert.equal(existsSync(tokenPath), false, 'ipc-session.json must not exist before OBS starts');
assert.deepEqual(listEasyBroadcastPipes(), [], 'No easybroadcast pipes before OBS starts');

const tempRecDir = mkdtempSync(join(tmpdir(), 'eb-obs-p1-rec-'));
const backupDir = mkdtempSync(join(tmpdir(), 'eb-obs-p1-bak-'));
const globalIniBak = existsSync(globalIni) ? join(backupDir, 'global.ini') : null;
const userIniBak = existsSync(userIni) ? join(backupDir, 'user.ini') : null;
if (globalIniBak) copyFileSync(globalIni, globalIniBak);
if (userIniBak) {
  copyFileSync(userIni, userIniBak);
  const patched = readFileSync(userIni, 'utf8')
    .replace(/ConfigOnNewProfile=true/gi, 'ConfigOnNewProfile=false')
    .replace(/ConfirmOnExit=true/gi, 'ConfirmOnExit=false')
    .replace(/^DockState=.*$/gm, 'DockState=');
  writeFileSync(userIni, patched, 'utf8');
}

// Isolated OBS profile + scene collection
mkdirSync(profileDir, { recursive: true });
const basicIniContent = [
  '[General]',
  `Name=${TEST_PROFILE}`,
  '',
  '[Output]',
  'Mode=Simple',
  '',
  '[SimpleOutput]',
  `FilePath=${tempRecDir.replace(/\\/g, '/')}`,
  'RecFormat2=mkv',
  'VBitrate=2500',
  'ABitrate=128',
  'StreamEncoder=x264',
  'RecEncoder=x264',
  '',
  '[Video]',
  'BaseCX=1280',
  'BaseCY=720',
  'OutputCX=1280',
  'OutputCY=720',
  'FPSType=0',
  'FPSCommon=30',
  '',
].join('\n');
writeFileSync(join(profileDir, 'basic.ini'), basicIniContent, 'utf8');
writeFileSync(
  join(profileDir, 'service.json'),
  JSON.stringify({ type: 'rtmp_custom', settings: { server: '', key: '' } }, null, 2),
  'utf8',
);

const sceneCollection = {
  name: TEST_COLLECTION,
  AuxAudioDevice1: {
    prev_ver: 536936450,
    name: 'Test Mic',
    uuid: '11111111-1111-4111-8111-111111111101',
    id: 'wasapi_input_capture',
    versioned_id: 'wasapi_input_capture',
    settings: { device_id: 'default' },
    mixers: 255,
    volume: 1.0,
    enabled: true,
    muted: false,
  },
  sources: [
    {
      prev_ver: 536936450,
      name: 'Test Color',
      uuid: '11111111-1111-4111-8111-111111111102',
      id: 'color_source_v3',
      versioned_id: 'color_source_v3',
      settings: { width: 1280, height: 720 },
      mixers: 0,
      volume: 1.0,
      enabled: true,
      muted: false,
    },
    {
      prev_ver: 536936450,
      name: 'Missing Media',
      uuid: '11111111-1111-4111-8111-111111111103',
      id: 'ffmpeg_source',
      versioned_id: 'ffmpeg_source',
      settings: { is_local_file: true, local_file: 'C:/nonexistent-phase1-media-file.mp4' },
      mixers: 0,
      volume: 1.0,
      enabled: true,
      muted: false,
    },
    {
      prev_ver: 536936450,
      name: 'Main Scene',
      uuid: '11111111-1111-4111-8111-111111111104',
      id: 'scene',
      versioned_id: 'scene',
      settings: {
        id_counter: 1,
        custom_size: false,
        items: [
          {
            name: 'Test Color',
            source_uuid: '11111111-1111-4111-8111-111111111102',
            visible: true,
            locked: false,
            id: 1,
          },
          {
            name: 'Missing Media',
            source_uuid: '11111111-1111-4111-8111-111111111103',
            visible: true,
            locked: false,
            id: 2,
          },
        ],
      },
      mixers: 0,
      volume: 1.0,
      enabled: true,
      muted: false,
      canvas_uuid: '6c69626f-6273-4c00-9d88-c5136d61696e',
    },
    {
      prev_ver: 536936450,
      name: 'Secondary Scene',
      uuid: '11111111-1111-4111-8111-111111111105',
      id: 'scene',
      versioned_id: 'scene',
      settings: {
        id_counter: 0,
        custom_size: false,
        items: [],
      },
      mixers: 0,
      volume: 1.0,
      enabled: true,
      muted: false,
      canvas_uuid: '6c69626f-6273-4c00-9d88-c5136d61696e',
    },
  ],
  scene_order: [{ name: 'Main Scene' }, { name: 'Secondary Scene' }],
  current_scene: 'Main Scene',
  current_program_scene: 'Main Scene',
  current_transition: 'Fade',
  transition_duration: 100,
  transitions: [{ name: 'Fade', id: 'fade_transition', settings: {} }],
  resolution: { x: 1280, y: 720 },
  version: 2,
};
const umumScenePath = join(appDataObs, 'basic', 'scenes', 'umum.json');
if (existsSync(umumScenePath)) {
  try {
    const umum = JSON.parse(readFileSync(umumScenePath, 'utf8'));
    if (umum && typeof umum.modules === 'object' && umum.modules !== null) {
      sceneCollection.modules = globalThis.structuredClone(umum.modules);
      if (
        typeof sceneCollection.modules['advanced-scene-switcher'] === 'object' &&
        sceneCollection.modules['advanced-scene-switcher'] !== null
      ) {
        sceneCollection.modules['advanced-scene-switcher'].active = false;
      }
    }
  } catch {
    // ignore optional host module defaults
  }
}
writeFileSync(sceneFile, JSON.stringify(sceneCollection, null, 2), 'utf8');

const validator = new ContractValidator(schemasDir);
const supervisor = new ObsConnectionSupervisor({
  transport: new WindowsNamedPipeTransport(),
  tokenPath,
  validator,
  baseBackoffMs: 250,
  maxBackoffMs: 1000,
});
const runtime = createProductionRuntime(supervisor, { pollIntervalMs: 1000 });

let child = null;
let exitPromise = null;
const beforeLog = getNewestLogFile();

try {
  console.log('[obs-p1] Launching OBS Studio 32.1.2 with isolated profile/collection...');
  child = spawn(
    obsExe,
    [
      '--profile',
      TEST_PROFILE,
      '--collection',
      TEST_COLLECTION,
      '--disable-updater',
      '--disable-missing-files-check',
    ],
    { cwd: obsDir, stdio: 'ignore', detached: false },
  );
  exitPromise = new Promise((res) => {
    child.once('exit', (code, signal) => res({ code, signal }));
  });

  supervisor.start();
  await waitFor(
    () => supervisor.getStatusSnapshot().state === 'AUTHENTICATED',
    25_000,
    'OBS plugin IPC authenticated',
  );
  await waitFor(
    async () => {
      const st = await runtime.engine.execute('obs.getPluginStatus', {});
      if (!st.ok || st.data?.frontendReady !== true) {
        console.log('[obs-p1] Waiting frontendReady, got:', JSON.stringify(st));
        return false;
      }
      return true;
    },
    15_000,
    'OBS frontendReady === true',
  );

  const pluginSt = await runtime.engine.executeOrThrow('obs.getPluginStatus', {});
  console.log('[obs-p1] Plugin status:', JSON.stringify(pluginSt));
  assert.equal(pluginSt.pluginLoaded, true);
  assert.equal(pluginSt.obsVersion, '32.1.2');
  runtime.context.start();

  const events = [];
  supervisor.on('obsEvent', (ev) => events.push(ev));

  // 1. Scenes
  const scenes = await runtime.scenes.listScenes();
  assert.ok(scenes.scenes.some((s) => s.name === 'Main Scene'));
  assert.ok(scenes.scenes.some((s) => s.name === 'Secondary Scene'));
  const sw1 = await runtime.scenes.switchScene({ sceneName: 'Secondary Scene' });
  assert.equal(sw1.activeSceneName, 'Secondary Scene');
  assert.equal(sw1.verified, true);
  await waitFor(() => events.some((e) => e.eventType === 'scene.changed'), 5_000, 'scene.changed');
  const sw2 = await runtime.scenes.switchScene({ sceneName: 'Main Scene' });
  assert.equal(sw2.activeSceneName, 'Main Scene');
  const badScene = await runtime.engine.execute('scene.switch', { sceneName: 'DoesNotExist' });
  assert.equal(badScene.error?.code, 'TARGET_NOT_FOUND');
  console.log('[obs-p1] Scenes OK');

  // 2. Sources & visibility
  const srcs = await runtime.sources.listSources();
  assert.ok(srcs.sources.some((s) => s.name === 'Test Color'));
  const srcInfo = await runtime.sources.getSourceInfo({ sourceName: 'Test Color' });
  assert.equal(srcInfo.name, 'Test Color');
  const items = await runtime.sources.listSourcesForScene({ sceneName: 'Main Scene' });
  assert.ok(items.items.some((i) => i.sourceName === 'Test Color'));
  const hideRes = await runtime.sources.setVisibility({
    sceneName: 'Main Scene',
    sourceName: 'Test Color',
    visible: false,
  });
  assert.equal(hideRes.visible, false);
  const showRes = await runtime.sources.setVisibility({
    sceneName: 'Main Scene',
    sourceName: 'Test Color',
    visible: true,
  });
  assert.equal(showRes.visible, true);
  console.log('[obs-p1] Sources & visibility OK');

  // 3. Audio & devices
  const audioSrcs = await runtime.audio.listAudioSources();
  assert.ok(audioSrcs.sources.some((a) => a.name === 'Test Mic'));
  const volRes = await runtime.audio.setVolume({ sourceName: 'Test Mic', volumeDb: -6 });
  assert.equal(volRes.verified, true);
  const muteRes = await runtime.audio.setMute({ sourceName: 'Test Mic', muted: true });
  assert.equal(muteRes.muted, true);
  await runtime.audio.setMute({ sourceName: 'Test Mic', muted: false });
  const audioDevs = await runtime.audio.listAudioDevices();
  console.log(
    `[obs-p1] Audio OK (inputDevices=${audioDevs.inputDevices.length}, outputDevices=${audioDevs.outputDevices.length})`,
  );

  const devList = await runtime.devices.listDevices();
  const missingMedia = devList.obsConfiguredDevices.find((d) => d.sourceName === 'Missing Media');
  assert.ok(missingMedia, 'Missing Media must appear in obsConfiguredDevices');
  assert.equal(missingMedia.availability, 'UNAVAILABLE');
  console.log('[obs-p1] Device detection OK (Missing Media -> UNAVAILABLE)');

  // 4. Recording (real file creation!)
  const recStart = await runtime.outputs.startRecording();
  assert.equal(recStart.active, true);
  const dupRec = await runtime.engine.execute('output.startRecording', {});
  assert.equal(dupRec.error?.code, 'CONFLICT_STATE');
  await new Promise((r) => setTimeout(r, 1500));
  const recStop = await runtime.outputs.stopRecording();
  assert.equal(recStop.active, false);
  const recFiles = readdirSync(tempRecDir);
  assert.ok(recFiles.length >= 1, 'Expected at least 1 recording file on disk');
  const recSize = statSync(join(tempRecDir, recFiles[0])).size;
  assert.ok(recSize > 0, `Expected recording size > 0, got ${recSize}`);
  console.log(`[obs-p1] Recording OK (${recFiles[0]}, ${recSize} bytes)`);

  // 5. Virtual Camera
  const vcamRes = await runtime.engine.execute('output.startVirtualCam', {});
  if (vcamRes.ok) {
    assert.equal(vcamRes.data?.active, true);
    const dupVcam = await runtime.engine.execute('output.startVirtualCam', {});
    assert.equal(dupVcam.error?.code, 'CONFLICT_STATE');
    const vcamStop = await runtime.outputs.stopVirtualCam();
    assert.equal(vcamStop.active, false);
    console.log('[obs-p1] Virtual Camera start/conflict/stop OK');
  } else {
    console.log(
      `[obs-p1] Virtual Camera unavailable on host: ${vcamRes.error?.code} (${vcamRes.error?.message})`,
    );
  }

  // 6. Streaming without credentials -> must NOT silently succeed
  const streamRes = await runtime.engine.execute('output.startStreaming', {});
  assert.equal(streamRes.ok, false, 'startStreaming without credentials must fail cleanly');
  const outSt = await runtime.outputs.getStatus();
  assert.equal(outSt.streaming.active, false);
  console.log(`[obs-p1] Unconfigured streaming failure verified: ${streamRes.error?.code}`);

  // 7. System telemetry & Context Monitor
  await runtime.context.refreshAll();
  const ctx = runtime.context.getContext();
  assert.equal(ctx.activeScene.status, 'AVAILABLE');
  assert.equal(ctx.telemetry.obsVersion.value, '32.1.2');
  assert.equal(ctx.telemetry.activeFps.status, 'AVAILABLE');
  assert.equal(ctx.telemetry.cpuUsagePercent.status, 'AVAILABLE');
  assert.equal(ctx.telemetry.processResidentBytes.status, 'AVAILABLE');
  assert.equal(ctx.telemetry.gpuUsagePercent.status, 'UNSUPPORTED');
  console.log(
    `[obs-p1] Telemetry OK (fps=${ctx.telemetry.activeFps.value}, cpu=${ctx.telemetry.cpuUsagePercent.value?.toFixed(2)}%, memMB=${Math.round((ctx.telemetry.processResidentBytes.value ?? 0) / 1048576)})`,
  );

  // 8. Graceful shutdown & STALE transition
  const exitInfo = await closeObsGracefully(child, exitPromise);
  assert.equal(exitInfo.code, 0, `OBS exited with code ${exitInfo.code}`);
  await waitFor(
    () => runtime.context.getContext().activeScene.status === 'STALE',
    5_000,
    'Context transitions to STALE on OBS exit',
  );
  await waitFor(() => !existsSync(tokenPath), 5_000, 'Token file removed on OBS exit');
  await waitFor(() => listEasyBroadcastPipes().length === 0, 5_000, 'Named pipe removed on exit');
  assert.deepEqual(getSentinelFiles(), [], 'No .sentinel crash files after OBS exit');

  const afterLog = getNewestLogFile();
  assert.ok(afterLog && afterLog !== beforeLog, 'Expected a new OBS log file');
  const logText = readFileSync(afterLog, 'utf8');
  const ebLines = logText.split(/\r?\n/).filter((l) => l.includes('[obs-easybroadcast]'));
  assert.ok(
    ebLines.some((l) => l.includes('loaded')),
    'Expected plugin load log line',
  );
  assert.ok(
    ebLines.some((l) => l.includes('unloaded')),
    'Expected plugin unload log line',
  );
  console.log('[obs-p1] OBS log excerpt:\n' + ebLines.join('\n'));
  console.log('[obs-p1] ALL LIVE OBS 32.1.2 PHASE 1 VERIFICATIONS PASSED');
} finally {
  runtime.context.stop();
  supervisor.stop();
  try {
    if (child && getRunningObsPids().includes(child.pid ?? -1)) {
      child.kill();
    }
  } catch {
    // ignore
  }
  if (globalIniBak && existsSync(globalIniBak)) copyFileSync(globalIniBak, globalIni);
  if (userIniBak && existsSync(userIniBak)) copyFileSync(userIniBak, userIni);
  rmSync(profileDir, { recursive: true, force: true });
  rmSync(sceneFile, { force: true });
  rmSync(sceneFileBak, { force: true });
  rmSync(tempRecDir, { recursive: true, force: true });
  rmSync(backupDir, { recursive: true, force: true });
}
