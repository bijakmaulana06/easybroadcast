import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { existsSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { ContractValidator, randomHex } from '@easybroadcast/contracts';
import {
  ObsConnectionSupervisor,
  WindowsNamedPipeTransport,
  createProductionRuntime,
} from '../services/companion/dist/index.js';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const hostExe = join(root, 'build', 'native', 'bin', 'easybroadcast_native_host.exe');
const schemasDir = join(root, 'packages', 'contracts', 'schemas');

if (process.platform !== 'win32') {
  console.error('[e2e-phase1] Windows-only verification.');
  process.exit(1);
}
if (!existsSync(hostExe)) {
  console.error(`[e2e-phase1] Missing native host: ${hostExe}`);
  process.exit(1);
}

const tempDir = mkdtempSync(join(tmpdir(), 'eb-p1-e2e-'));
const tokenPath = join(tempDir, 'ipc-session.json');
const pipeSuffix = `p1-e2e-${randomHex(6)}`;

function startNativeHost(runtimeDir, suffix, extraArgs = []) {
  return new Promise((resolveReady, rejectReady) => {
    const child = spawn(
      hostExe,
      [
        '--schemas-dir',
        schemasDir,
        '--runtime-dir',
        runtimeDir,
        '--pipe-suffix',
        suffix,
        ...extraArgs,
      ],
      { stdio: ['pipe', 'pipe', 'pipe'] },
    );
    let stdoutBuf = '';
    let settled = false;
    const timer = setTimeout(() => {
      if (!settled) {
        settled = true;
        child.kill();
        rejectReady(new Error('Timed out waiting for native host ready line'));
      }
    }, 10_000);

    child.stdout.on('data', (chunk) => {
      stdoutBuf += chunk.toString('utf8');
      const nl = stdoutBuf.indexOf('\n');
      if (nl !== -1 && !settled) {
        settled = true;
        clearTimeout(timer);
        const info = JSON.parse(stdoutBuf.slice(0, nl).trim());
        resolveReady({ child, info });
      }
    });
    child.on('exit', (code) => {
      if (!settled) {
        settled = true;
        clearTimeout(timer);
        rejectReady(new Error(`Native host exited early with code ${code}`));
      }
    });
  });
}

async function waitFor(fn, timeoutMs, label) {
  const start = Date.now();
  while (!fn()) {
    if (Date.now() - start > timeoutMs) {
      throw new Error(`Timed out waiting for: ${label}`);
    }
    await new Promise((r) => setTimeout(r, 25));
  }
}

let host = null;
let failHost = null;

try {
  const validator = new ContractValidator(schemasDir);
  const supervisor = new ObsConnectionSupervisor({
    transport: new WindowsNamedPipeTransport(),
    tokenPath,
    validator,
    baseBackoffMs: 100,
    maxBackoffMs: 300,
  });
  const runtime = createProductionRuntime(supervisor, { pollIntervalMs: 500 });
  runtime.context.start();

  // 1. Offline behavior
  const offlineRes = await runtime.engine.execute('scene.list', {});
  assert.equal(offlineRes.ok, false);
  assert.equal(offlineRes.error?.code, 'OBS_NOT_CONNECTED');

  // 2. Start native host & connect
  host = await startNativeHost(tempDir, pipeSuffix);

  supervisor.start();
  await waitFor(
    () => supervisor.getStatusSnapshot().state === 'AUTHENTICATED',
    5_000,
    'supervisor authenticated',
  );
  assert.equal(supervisor.getStatusSnapshot().connectionState, 'CONNECTED');

  const receivedEvents = [];
  supervisor.on('obsEvent', (ev) => receivedEvents.push(ev));

  // 3. Scenes
  const scenes = await runtime.scenes.listScenes();
  assert.ok(scenes.scenes.length >= 2);
  const initialActive = scenes.activeSceneName;
  const targetScene = scenes.scenes.find((s) => !s.isActive);
  assert.ok(targetScene);
  const switched = await runtime.scenes.switchScene({ sceneName: targetScene.name });
  assert.equal(switched.activeSceneName, targetScene.name);
  assert.equal(switched.verified, true);
  await waitFor(
    () => receivedEvents.some((e) => e.eventType === 'scene.changed'),
    3_000,
    'scene.changed event',
  );

  const badScene = await runtime.engine.execute('scene.switch', { sceneName: 'NoSuchScene' });
  assert.equal(badScene.ok, false);
  assert.equal(badScene.error?.code, 'TARGET_NOT_FOUND');

  // 4. Sources
  const srcList = await runtime.sources.listSources();
  assert.ok(srcList.sources.length >= 1);
  const sceneForItems = initialActive ?? scenes.scenes[0].name;
  const firstItem = (await runtime.sources.listSourcesForScene({ sceneName: sceneForItems }))
    .items[0];
  assert.ok(firstItem);
  const vis = await runtime.sources.setVisibility({
    sceneName: sceneForItems,
    sourceName: firstItem.sourceName,
    visible: !firstItem.visible,
  });
  assert.equal(vis.visible, !firstItem.visible);
  assert.equal(vis.verified, true);
  await waitFor(
    () => receivedEvents.some((e) => e.eventType === 'source.visibilityChanged'),
    3_000,
    'source.visibilityChanged event',
  );

  const badSrc = await runtime.engine.execute('source.getInfo', { sourceName: 'MissingSource' });
  assert.equal(badSrc.ok, false);
  assert.equal(badSrc.error?.code, 'TARGET_NOT_FOUND');

  // 5. Audio
  const audioList = await runtime.audio.listAudioSources();
  assert.ok(audioList.sources.length >= 1);
  const mic = audioList.sources[0];
  const vol = await runtime.audio.setVolume({ sourceName: mic.name, volumeDb: -12 });
  assert.equal(vol.verified, true);
  const mute = await runtime.audio.setMute({ sourceName: mic.name, muted: true });
  assert.equal(mute.muted, true);
  const audioDevs = await runtime.audio.listAudioDevices();
  assert.ok(audioDevs.inputDevices.length >= 1);

  // 6. Outputs (stream, record, virtualcam + duplicate conflicts)
  const streamStart = await runtime.outputs.startStreaming();
  assert.equal(streamStart.active, true);
  const dupStream = await runtime.engine.execute('output.startStreaming', {});
  assert.equal(dupStream.error?.code, 'CONFLICT_STATE');
  const streamStop = await runtime.outputs.stopStreaming();
  assert.equal(streamStop.active, false);

  const recStart = await runtime.outputs.startRecording();
  assert.equal(recStart.active, true);
  const recStop = await runtime.outputs.stopRecording();
  assert.equal(recStop.active, false);

  const vcamStart = await runtime.outputs.startVirtualCam();
  assert.equal(vcamStart.active, true);
  const vcamStop = await runtime.outputs.stopVirtualCam();
  assert.equal(vcamStop.active, false);

  // 7. Device detection (missing device reported UNAVAILABLE)
  const devList = await runtime.devices.listDevices();
  assert.ok(devList.osDevices.some((d) => d.state === 'AVAILABLE'));
  assert.ok(devList.obsConfiguredDevices.some((d) => d.availability === 'UNAVAILABLE'));

  // 8. System telemetry & Context Monitor
  await runtime.context.refreshAll();
  const ctx = runtime.context.getContext();
  assert.equal(ctx.activeScene.status, 'AVAILABLE');
  assert.equal(ctx.telemetry.activeFps.status, 'UNAVAILABLE');
  assert.equal(ctx.telemetry.gpuUsagePercent.status, 'UNSUPPORTED');

  // 9. Malformed request rejection (raw IPC -> native server validation)
  await assert.rejects(
    () => supervisor.sendRawRequest('scene.switch', {}),
    (err) => err?.code === 'INVALID_SCHEMA',
  );

  // 10. Permission denial & cancellation
  runtime.engine.setPermissionPolicy({ allowedTiers: new Set(['READ_ONLY']) });
  const denied = await runtime.engine.execute('scene.switch', {
    sceneName: scenes.scenes[0].name,
  });
  assert.equal(denied.error?.code, 'PERMISSION_DENIED');
  runtime.engine.setPermissionPolicy({});

  const ac = new globalThis.AbortController();
  ac.abort();
  const cancelled = await runtime.engine.execute('scene.list', {}, { signal: ac.signal });
  assert.equal(cancelled.status, 'CANCELLED');
  assert.equal(cancelled.error?.code, 'EXECUTION_CANCELLED');

  // 11. Mid-session crash -> STALE -> restart -> reconnect -> AVAILABLE
  host.child.kill('SIGKILL');
  await waitFor(
    () => runtime.context.getContext().activeScene.status === 'STALE',
    5_000,
    'context transitions to STALE on crash',
  );

  host = await startNativeHost(tempDir, pipeSuffix);
  await waitFor(
    () =>
      supervisor.getStatusSnapshot().state === 'AUTHENTICATED' &&
      runtime.context.getContext().activeScene.status === 'AVAILABLE',
    6_000,
    'reconnected and context AVAILABLE again',
  );

  supervisor.stop();
  runtime.context.stop();
  host.child.kill();

  // 12. Failed stream start (--fail-stream-start)
  const failDir = join(tempDir, 'fail-host');
  failHost = await startNativeHost(failDir, `p1-fail-${randomHex(6)}`, ['--fail-stream-start']);

  const failSup = new ObsConnectionSupervisor({
    transport: new WindowsNamedPipeTransport(),
    tokenPath: failHost.info.tokenPath,
    validator,
  });
  const failRuntime = createProductionRuntime(failSup, { pollIntervalMs: 0 });
  failSup.start();
  await waitFor(
    () => failSup.getStatusSnapshot().state === 'AUTHENTICATED',
    5_000,
    'failSup authenticated',
  );
  const failStream = await failRuntime.engine.execute('output.startStreaming', {});
  assert.equal(failStream.ok, false);
  assert.equal(failStream.error?.code, 'STATE_VERIFICATION_FAILED');

  failSup.stop();
  failHost.child.kill();
  console.log('[e2e-phase1] ALL PHASE 1 E2E CHECKS PASSED');
} finally {
  try {
    host?.child?.kill();
  } catch {
    // ignore
  }
  try {
    failHost?.child?.kill();
  } catch {
    // ignore
  }
  rmSync(tempDir, { recursive: true, force: true });
}
