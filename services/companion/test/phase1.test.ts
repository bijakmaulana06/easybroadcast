import { randomUUID } from 'node:crypto';
import { EventEmitter } from 'node:events';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { afterEach, describe, expect, it } from 'vitest';
import {
  ContractValidator,
  PROTOCOL_VERSION,
  clientProofInput,
  frameMacInput,
  hmacHex,
  randomHex,
  secretFromHex,
  serverProofInput,
  type IpcEnvelope,
  type ObsEventPayload,
  type SessionTokenFile,
  type SignedFrame,
} from '@easybroadcast/contracts';
import {
  BoundedExecutionLogger,
  CommandEngine,
  CommandEngineError,
  ObsConnectionSupervisor,
  PermissionPolicyEvaluator,
  SceneController,
  createProductionRuntime,
  type IpcClientTransport,
  type IpcStreamConnection,
} from '../src/index.js';

class MockIpcStream extends EventEmitter implements IpcStreamConnection {
  closed = false;
  maxFrameBytes = 16 * 1024;
  readonly writtenFrames: string[] = [];
  private readonly onClientFrame: (raw: string, stream: MockIpcStream) => void;

  constructor(onClientFrame: (raw: string, stream: MockIpcStream) => void) {
    super();
    this.onClientFrame = onClientFrame;
  }

  setMaxFrameBytes(limit: number): void {
    this.maxFrameBytes = limit;
  }

  writeFrame(payload: string): void {
    this.writtenFrames.push(payload);
    queueMicrotask(() => this.onClientFrame(payload, this));
  }

  sendToClient(payload: string): void {
    if (!this.closed) {
      this.emit('frame', payload);
    }
  }

  close(): void {
    if (!this.closed) {
      this.closed = true;
      this.emit('close');
    }
  }
}

interface MockServerState {
  activeSceneName: string;
  scenes: Array<{ name: string; uuid: string; index: number; itemCount: number }>;
  sceneItems: Record<
    string,
    Array<{
      sceneItemId: number;
      sourceName: string;
      sourceUuid: string;
      sourceTypeId: string;
      visible: boolean;
      locked: boolean;
      isGroup: boolean;
    }>
  >;
  audioSources: Array<{
    name: string;
    uuid: string;
    typeId: string;
    volumeMul: number;
    volumeDb: number;
    muted: boolean;
  }>;
  streamingActive: boolean;
  recordingActive: boolean;
  virtualCamActive: boolean;
  delayRequestMs?: number;
  corruptVerifyScene?: boolean;
}

function createMockTransportAndServer(
  token: SessionTokenFile,
  state: MockServerState,
): {
  transport: IpcClientTransport;
  emitObsEvent: (ev: ObsEventPayload) => void;
  disconnectAll: () => void;
} {
  let activeStream: MockIpcStream | null = null;
  let s2cSeq = 1;
  let clientNonce = '';
  let serverNonce = '';
  const secretBuf = secretFromHex(token.secretHex);

  const sendSigned = (stream: MockIpcStream, env: IpcEnvelope) => {
    const envelopeJson = JSON.stringify(env);
    const seq = s2cSeq++;
    const mac = hmacHex(
      secretBuf,
      frameMacInput(token.sessionId, clientNonce, serverNonce, 's2c', seq, envelopeJson),
    );
    const frame: SignedFrame = { seq, direction: 's2c', envelopeJson, mac };
    stream.sendToClient(JSON.stringify(frame));
  };

  const handleRequest = (env: IpcEnvelope, stream: MockIpcStream) => {
    const replyOk = (payload: Record<string, unknown>) => {
      sendSigned(stream, {
        protocolVersion: PROTOCOL_VERSION,
        messageId: `r_${randomHex(6)}`,
        correlationId: env.messageId,
        timestampMs: Date.now(),
        kind: 'response',
        command: env.command,
        payload,
      });
    };
    const replyErr = (code: string, message: string, retryable = false) => {
      sendSigned(stream, {
        protocolVersion: PROTOCOL_VERSION,
        messageId: `r_${randomHex(6)}`,
        correlationId: env.messageId,
        timestampMs: Date.now(),
        kind: 'response',
        command: env.command,
        payload: {},
        error: { code: code as never, message, retryable },
      });
    };

    const dispatch = () => {
      switch (env.command) {
        case 'system.ping':
          replyOk({ pong: true, echo: env.payload['echo'], serverTimeMs: Date.now() });
          break;
        case 'system.getStatus':
          replyOk({
            service: 'easybroadcast-native',
            version: '0.1.0',
            mode: 'standalone-host',
            uptimeMs: 100,
            authenticated: true,
          });
          break;
        case 'obs.getPluginStatus':
          replyOk({
            pluginLoaded: true,
            obsVersion: '32.1.2',
            frontendReady: true,
            ipcClientsConnected: 1,
          });
          break;
        case 'scene.list':
          replyOk({
            activeSceneName: state.activeSceneName,
            previewSceneName: null,
            studioMode: false,
            scenes: state.scenes.map((s) => ({
              ...s,
              isActive: s.name === state.activeSceneName,
            })),
          });
          break;
        case 'scene.getActive': {
          const active = state.scenes.find((s) => s.name === state.activeSceneName);
          replyOk({
            name: active?.name ?? null,
            uuid: active?.uuid ?? null,
            itemCount: active?.itemCount ?? 0,
            transitionName: 'Fade',
            transitionDurationMs: 300,
          });
          break;
        }
        case 'scene.switch': {
          const targetName =
            (env.payload['sceneName'] as string | undefined) ??
            state.scenes.find((s) => s.uuid === env.payload['sceneUuid'])?.name;
          const target = state.scenes.find((s) => s.name === targetName);
          if (!target) {
            replyErr('TARGET_NOT_FOUND', 'Scene not found');
            return;
          }
          const prev = state.activeSceneName;
          if (!state.corruptVerifyScene) {
            state.activeSceneName = target.name;
          }
          replyOk({
            previousSceneName: prev,
            activeSceneName: target.name,
            activeSceneUuid: target.uuid,
            verified: true,
          });
          break;
        }
        case 'source.list':
          replyOk({
            sources: [
              {
                name: 'Cam 1',
                uuid: 'src-cam-1',
                typeId: 'color_source_v3',
                unversionedTypeId: 'color_source',
                hasVideo: true,
                hasAudio: false,
                active: true,
                showing: true,
              },
            ],
          });
          break;
        case 'source.getInfo':
          replyOk({
            name: 'Cam 1',
            uuid: 'src-cam-1',
            typeId: 'color_source_v3',
            unversionedTypeId: 'color_source',
            hasVideo: true,
            hasAudio: false,
            active: true,
            showing: true,
            width: 1920,
            height: 1080,
            configuredDeviceId: null,
          });
          break;
        case 'source.listForScene': {
          const sName = (env.payload['sceneName'] as string | undefined) ?? state.activeSceneName;
          const scene = state.scenes.find((s) => s.name === sName);
          replyOk({
            sceneName: sName,
            sceneUuid: scene?.uuid ?? 'scene-1',
            items: state.sceneItems[sName] ?? [],
          });
          break;
        }
        case 'source.getVisibility': {
          const sName = env.payload['sceneName'] as string;
          const items = state.sceneItems[sName] ?? [];
          const item = items.find(
            (i) =>
              i.sceneItemId === env.payload['sceneItemId'] ||
              i.sourceName === env.payload['sourceName'],
          );
          if (!item) {
            replyErr('TARGET_NOT_FOUND', 'Item not found');
            return;
          }
          replyOk({
            sceneName: sName,
            sceneItemId: item.sceneItemId,
            sourceName: item.sourceName,
            visible: item.visible,
          });
          break;
        }
        case 'source.setVisibility': {
          const sName = env.payload['sceneName'] as string;
          const items = state.sceneItems[sName] ?? [];
          const item = items.find(
            (i) =>
              i.sceneItemId === env.payload['sceneItemId'] ||
              i.sourceName === env.payload['sourceName'],
          );
          if (!item) {
            replyErr('TARGET_NOT_FOUND', 'Item not found');
            return;
          }
          item.visible = Boolean(env.payload['visible']);
          replyOk({
            sceneName: sName,
            sceneItemId: item.sceneItemId,
            sourceName: item.sourceName,
            visible: item.visible,
            verified: true,
          });
          break;
        }
        case 'audio.listSources':
          replyOk({
            sources: state.audioSources.map((a) => ({
              ...a,
              active: true,
              audioMixers: 63,
              configuredDeviceId: 'default',
              deviceAvailable: true,
              meter: {
                available: true,
                channels: 2,
                magnitudeDb: [-20, -21],
                peakDb: [-12, -13],
                inputPeakDb: [-12, -13],
                updatedAtMs: Date.now(),
              },
            })),
          });
          break;
        case 'audio.getSource': {
          const a = state.audioSources.find(
            (x) => x.name === env.payload['sourceName'] || x.uuid === env.payload['sourceUuid'],
          );
          if (!a) {
            replyErr('TARGET_NOT_FOUND', 'Audio source not found');
            return;
          }
          replyOk({
            ...a,
            active: true,
            audioMixers: 63,
            configuredDeviceId: 'default',
            deviceAvailable: true,
            meter: {
              available: true,
              channels: 2,
              magnitudeDb: [-20, -21],
              peakDb: [-12, -13],
              inputPeakDb: [-12, -13],
              updatedAtMs: Date.now(),
            },
          });
          break;
        }
        case 'audio.setVolume': {
          const a = state.audioSources.find(
            (x) => x.name === env.payload['sourceName'] || x.uuid === env.payload['sourceUuid'],
          );
          if (!a) {
            replyErr('TARGET_NOT_FOUND', 'Audio source not found');
            return;
          }
          if (typeof env.payload['volumeMul'] === 'number') {
            a.volumeMul = env.payload['volumeMul'];
            a.volumeDb = a.volumeMul <= 0 ? -100 : 20 * Math.log10(a.volumeMul);
          } else if (typeof env.payload['volumeDb'] === 'number') {
            a.volumeDb = env.payload['volumeDb'];
            a.volumeMul = a.volumeDb <= -100 ? 0 : 10 ** (a.volumeDb / 20);
          }
          replyOk({
            name: a.name,
            uuid: a.uuid,
            volumeMul: a.volumeMul,
            volumeDb: a.volumeDb,
            verified: true,
          });
          break;
        }
        case 'audio.setMute': {
          const a = state.audioSources.find(
            (x) => x.name === env.payload['sourceName'] || x.uuid === env.payload['sourceUuid'],
          );
          if (!a) {
            replyErr('TARGET_NOT_FOUND', 'Audio source not found');
            return;
          }
          a.muted = Boolean(env.payload['muted']);
          replyOk({ name: a.name, uuid: a.uuid, muted: a.muted, verified: true });
          break;
        }
        case 'audio.listDevices':
          replyOk({
            inputDevices: [
              {
                deviceId: 'mic-1',
                name: 'USB Mic',
                isDefault: true,
                state: 'AVAILABLE',
                discoverySource: 'mock',
              },
            ],
            outputDevices: [],
          });
          break;
        case 'output.getStatus':
          replyOk({
            streaming: {
              active: state.streamingActive,
              starting: false,
              stopping: false,
              reconnecting: false,
              totalBytes: 0,
              totalFrames: 0,
              droppedFrames: 0,
              congestion: 0,
              lastError: null,
              serviceConfigured: true,
            },
            recording: {
              active: state.recordingActive,
              paused: false,
              starting: false,
              stopping: false,
              outputPath: state.recordingActive ? 'C:/Rec/test.mkv' : null,
              lastRecordingPath: 'C:/Rec/test.mkv',
              totalBytes: 0,
              totalFrames: 0,
              droppedFrames: 0,
              lastError: null,
            },
            virtualCam: { active: state.virtualCamActive },
          });
          break;
        case 'output.startRecording':
          state.recordingActive = true;
          replyOk({
            active: true,
            verified: true,
            outputPath: 'C:/Rec/test.mkv',
            lastRecordingPath: 'C:/Rec/test.mkv',
          });
          break;
        case 'output.stopRecording':
          state.recordingActive = false;
          replyOk({
            active: false,
            verified: true,
            outputPath: null,
            lastRecordingPath: 'C:/Rec/test.mkv',
          });
          break;
        case 'device.list':
          replyOk({
            osDevices: [
              {
                deviceId: 'mic-1',
                name: 'USB Mic',
                kind: 'audio_input',
                isDefault: true,
                state: 'AVAILABLE',
                discoverySource: 'mock',
              },
            ],
            obsConfiguredDevices: [
              {
                sourceName: 'Missing Mic',
                sourceUuid: 'src-missing',
                sourceTypeId: 'wasapi_input_capture',
                kind: 'audio_input',
                configuredDeviceId: 'missing-id',
                localFile: null,
                availability: 'UNAVAILABLE',
                matchedOsDeviceName: null,
              },
            ],
          });
          break;
        case 'system.getTelemetry':
          replyOk({
            obsVersion: '32.1.2',
            activeFps: 60,
            totalRenderedFrames: 1000,
            laggedRenderedFrames: 0,
            cpuUsagePercent: 4.5,
            processResidentBytes: 256000000,
            physicalCores: 8,
            systemTotalMemoryBytes: 16000000000,
            systemAvailableMemoryBytes: 8000000000,
          });
          break;
        default:
          replyErr('UNSUPPORTED_OPERATION', `Unhandled mock command ${env.command}`);
      }
    };

    if (state.delayRequestMs && state.delayRequestMs > 0) {
      setTimeout(dispatch, state.delayRequestMs);
    } else {
      dispatch();
    }
  };

  const transport: IpcClientTransport = {
    async connect() {
      s2cSeq = 1;
      const stream = new MockIpcStream((raw) => {
        const parsed = JSON.parse(raw) as Record<string, unknown>;
        if ('envelopeJson' in parsed) {
          const frame = parsed as unknown as SignedFrame;
          const env = JSON.parse(frame.envelopeJson) as IpcEnvelope;
          handleRequest(env, stream);
          return;
        }
        const env = parsed as unknown as IpcEnvelope;
        if (env.command === 'auth.hello') {
          clientNonce = env.payload['clientNonce'] as string;
          serverNonce = randomHex(32);
          const ts = Date.now();
          const proof = hmacHex(
            secretBuf,
            serverProofInput(token.sessionId, clientNonce, serverNonce, ts),
          );
          stream.sendToClient(
            JSON.stringify({
              protocolVersion: PROTOCOL_VERSION,
              messageId: `c_${randomHex(6)}`,
              correlationId: env.messageId,
              timestampMs: ts,
              kind: 'response',
              command: 'auth.challenge',
              payload: {
                protocolVersion: PROTOCOL_VERSION,
                sessionId: token.sessionId,
                serverNonce,
                serverTimestampMs: ts,
                serverProof: proof,
              },
            }),
          );
        } else if (env.command === 'auth.authenticate') {
          const expected = hmacHex(
            secretBuf,
            clientProofInput(
              token.sessionId,
              clientNonce,
              serverNonce,
              env.payload['clientAuthTimestampMs'] as number,
            ),
          );
          if (expected !== env.payload['clientProof']) {
            stream.close();
            return;
          }
          sendSigned(stream, {
            protocolVersion: PROTOCOL_VERSION,
            messageId: `a_${randomHex(6)}`,
            correlationId: env.messageId,
            timestampMs: Date.now(),
            kind: 'response',
            command: 'auth.authenticated',
            payload: {
              authenticated: true,
              serverVersion: 'mock-1.0',
            },
          });
        }
      });
      activeStream = stream;
      return stream;
    },
  };

  return {
    transport,
    emitObsEvent(ev: ObsEventPayload) {
      if (!activeStream || activeStream.closed) return;
      sendSigned(activeStream, {
        protocolVersion: PROTOCOL_VERSION,
        messageId: `e_${randomHex(6)}`,
        timestampMs: Date.now(),
        kind: 'event',
        command: 'obs.event',
        payload: ev as unknown as Record<string, unknown>,
      });
    },
    disconnectAll() {
      activeStream?.close();
    },
  };
}

const tempDirs: string[] = [];
afterEach(() => {
  for (const dir of tempDirs.splice(0)) {
    rmSync(dir, { recursive: true, force: true });
  }
});

function writeTempToken(token: SessionTokenFile): string {
  const dir = mkdtempSync(join(tmpdir(), 'eb-p1-unit-'));
  tempDirs.push(dir);
  const p = join(dir, 'ipc-session.json');
  writeFileSync(p, JSON.stringify(token), 'utf8');
  return p;
}

function makeDefaultState(): MockServerState {
  return {
    activeSceneName: 'Main',
    scenes: [
      { name: 'Main', uuid: 'scene-main', index: 0, itemCount: 1 },
      { name: 'BRB', uuid: 'scene-brb', index: 1, itemCount: 0 },
    ],
    sceneItems: {
      Main: [
        {
          sceneItemId: 1,
          sourceName: 'Cam 1',
          sourceUuid: 'src-cam-1',
          sourceTypeId: 'color_source_v3',
          visible: true,
          locked: false,
          isGroup: false,
        },
      ],
      BRB: [],
    },
    audioSources: [
      {
        name: 'Mic/Aux',
        uuid: 'audio-mic',
        typeId: 'wasapi_input_capture',
        volumeMul: 1.0,
        volumeDb: 0.0,
        muted: false,
      },
    ],
    streamingActive: false,
    recordingActive: false,
    virtualCamActive: false,
  };
}

async function waitUntil(pred: () => boolean, timeoutMs = 2_000): Promise<void> {
  const start = Date.now();
  while (!pred()) {
    if (Date.now() - start > timeoutMs) {
      throw new Error('Timed out waiting for condition');
    }
    await new Promise((r) => setTimeout(r, 15));
  }
}

describe('Phase 1 Production Command Engine', () => {
  it('executes commands through the 7-stage pipeline and logs records', async () => {
    const token: SessionTokenFile = {
      protocolVersion: PROTOCOL_VERSION,
      sessionId: randomUUID(),
      pipeName: '\\\\.\\pipe\\mock-eb',
      secretHex: randomHex(32),
      createdAtMs: Date.now(),
    };
    const tokenPath = writeTempToken(token);
    const state = makeDefaultState();
    const { transport } = createMockTransportAndServer(token, state);

    const supervisor = new ObsConnectionSupervisor({
      transport,
      tokenPath,
      validator: new ContractValidator(),
      heartbeatIntervalMs: 0,
    });
    const runtime = createProductionRuntime(supervisor, { pollIntervalMs: 0 });
    supervisor.start();
    await waitUntil(() => supervisor.getStatusSnapshot().state === 'AUTHENTICATED');

    expect(supervisor.getStatusSnapshot().connectionState).toBe('CONNECTED');

    const switched = await runtime.scenes.switchScene({ sceneName: 'BRB' });
    expect(switched.activeSceneName).toBe('BRB');
    expect(switched.verified).toBe(true);

    const vis = await runtime.sources.setVisibility({
      sceneName: 'Main',
      sourceName: 'Cam 1',
      visible: false,
    });
    expect(vis.visible).toBe(false);

    const vol = await runtime.audio.setVolume({ sourceName: 'Mic/Aux', volumeDb: -6 });
    expect(vol.verified).toBe(true);

    const mute = await runtime.audio.setMute({ sourceName: 'Mic/Aux', muted: true });
    expect(mute.muted).toBe(true);

    const recStart = await runtime.outputs.startRecording();
    expect(recStart.active).toBe(true);
    await expect(runtime.outputs.startRecording()).rejects.toMatchObject({
      code: 'CONFLICT_STATE',
    });
    const recStop = await runtime.outputs.stopRecording();
    expect(recStop.active).toBe(false);

    const devs = await runtime.devices.listDevices();
    expect(devs.obsConfiguredDevices[0]?.availability).toBe('UNAVAILABLE');

    const logs = runtime.engine.logger.list();
    expect(logs.some((r) => r.commandName === 'scene.switch' && r.status === 'SUCCEEDED')).toBe(
      true,
    );
    supervisor.stop();
  });

  it('rejects unknown commands, invalid schemas, permission denials, and post-verification mismatches', async () => {
    const token: SessionTokenFile = {
      protocolVersion: PROTOCOL_VERSION,
      sessionId: randomUUID(),
      pipeName: '\\\\.\\pipe\\mock-eb',
      secretHex: randomHex(32),
      createdAtMs: Date.now(),
    };
    const tokenPath = writeTempToken(token);
    const state = makeDefaultState();
    const { transport } = createMockTransportAndServer(token, state);

    const supervisor = new ObsConnectionSupervisor({
      transport,
      tokenPath,
      heartbeatIntervalMs: 0,
    });
    const engine = new CommandEngine({ supervisor });
    const scenes = new SceneController(engine);
    supervisor.start();
    await waitUntil(() => supervisor.getStatusSnapshot().state === 'AUTHENTICATED');

    const unknown = await engine.execute('scene.deleteAll', {});
    expect(unknown.ok).toBe(false);
    expect(unknown.error?.code).toBe('COMMAND_NOT_ALLOWED');
    expect(unknown.stage).toBe('SCHEMA_VALIDATION');

    const badSchema = await engine.execute('scene.switch', {});
    expect(badSchema.ok).toBe(false);
    expect(badSchema.error?.code).toBe('INVALID_SCHEMA');
    expect(badSchema.stage).toBe('SCHEMA_VALIDATION');

    const missingTarget = await engine.execute('scene.switch', { sceneName: 'NonExistent' });
    expect(missingTarget.ok).toBe(false);
    expect(missingTarget.error?.code).toBe('TARGET_NOT_FOUND');
    expect(missingTarget.stage).toBe('TARGET_VALIDATION');

    engine.setPermissionPolicy({ allowedTiers: new Set(['READ_ONLY']) });
    const denied = await engine.execute('scene.switch', { sceneName: 'BRB' });
    expect(denied.ok).toBe(false);
    expect(denied.error?.code).toBe('PERMISSION_DENIED');
    expect(denied.stage).toBe('PERMISSION_CHECK');

    engine.setPermissionPolicy({});
    state.corruptVerifyScene = true;
    await expect(scenes.switchScene({ sceneName: 'BRB' })).rejects.toBeInstanceOf(
      CommandEngineError,
    );
    const last = engine.logger.list(1)[0];
    expect(last?.error?.code).toBe('STATE_VERIFICATION_FAILED');
    expect(last?.stage).toBe('STATE_VERIFICATION');

    supervisor.stop();
  });

  it('supports timeout, AbortController cancellation, bounded logging, and stale session detection', async () => {
    const token: SessionTokenFile = {
      protocolVersion: PROTOCOL_VERSION,
      sessionId: randomUUID(),
      pipeName: '\\\\.\\pipe\\mock-eb',
      secretHex: randomHex(32),
      createdAtMs: Date.now(),
    };
    const tokenPath = writeTempToken(token);
    const state = makeDefaultState();
    state.delayRequestMs = 150;
    const { transport } = createMockTransportAndServer(token, state);

    const logger = new BoundedExecutionLogger(3);
    const supervisor = new ObsConnectionSupervisor({
      transport,
      tokenPath,
      heartbeatIntervalMs: 0,
    });
    const engine = new CommandEngine({ supervisor, logger });
    new SceneController(engine);
    supervisor.start();
    await waitUntil(() => supervisor.getStatusSnapshot().state === 'AUTHENTICATED');

    const timedOut = await engine.execute('scene.list', {}, { timeoutMs: 25 });
    expect(timedOut.error?.code).toBe('REQUEST_TIMEOUT');

    const ac = new AbortController();
    setTimeout(() => ac.abort(), 15);
    const cancelled = await engine.execute('scene.list', {}, { signal: ac.signal });
    expect(cancelled.status).toBe('CANCELLED');
    expect(cancelled.error?.code).toBe('EXECUTION_CANCELLED');

    state.delayRequestMs = 0;
    await engine.execute('scene.list', {});
    await engine.execute('scene.getActive', {});
    expect(logger.size).toBe(3);

    // Rotate sessionId on disk -> stale session detected
    writeFileSync(tokenPath, JSON.stringify({ ...token, sessionId: randomHex(16) }), 'utf8');
    expect(supervisor.checkStaleSession()).toBe(true);
    supervisor.stop();
  });

  it('tracks SystemContextMonitor availability, UNSUPPORTED GPU, event updates, and STALE on disconnect', async () => {
    const token: SessionTokenFile = {
      protocolVersion: PROTOCOL_VERSION,
      sessionId: randomUUID(),
      pipeName: '\\\\.\\pipe\\mock-eb',
      secretHex: randomHex(32),
      createdAtMs: Date.now(),
    };
    const tokenPath = writeTempToken(token);
    const state = makeDefaultState();
    const { transport, emitObsEvent, disconnectAll } = createMockTransportAndServer(token, state);

    const supervisor = new ObsConnectionSupervisor({
      transport,
      tokenPath,
      heartbeatIntervalMs: 0,
      baseBackoffMs: 50,
    });
    const runtime = createProductionRuntime(supervisor, { pollIntervalMs: 0 });
    runtime.context.start();
    supervisor.start();
    await waitUntil(() => runtime.context.getContext().activeScene.status === 'AVAILABLE');

    const ctx1 = runtime.context.getContext();
    expect(ctx1.activeScene.value).toBe('Main');
    expect(ctx1.telemetry.activeFps.status).toBe('AVAILABLE');
    expect(ctx1.telemetry.activeFps.value).toBe(60);
    expect(ctx1.telemetry.gpuUsagePercent.status).toBe('UNSUPPORTED');

    state.activeSceneName = 'BRB';
    emitObsEvent({
      eventType: 'scene.changed',
      occurredAtMs: Date.now(),
      data: { sceneName: 'BRB' },
    });
    await waitUntil(() => runtime.context.getContext().activeScene.value === 'BRB');

    disconnectAll();
    await waitUntil(() => runtime.context.getContext().activeScene.status === 'STALE');
    expect(runtime.context.getContext().telemetry.activeFps.status).toBe('STALE');

    runtime.context.stop();
    supervisor.stop();
  });

  it('evaluates PermissionPolicyEvaluator rules deterministically', () => {
    const policy = new PermissionPolicyEvaluator({
      allowedTiers: new Set(['READ_ONLY', 'PRODUCTION_CONTROL']),
      deniedCommands: new Set(['scene.switch']),
    });
    expect(policy.evaluate('scene.list', 'READ_ONLY').allowed).toBe(true);
    expect(policy.evaluate('scene.switch', 'PRODUCTION_CONTROL').allowed).toBe(false);
    expect(policy.evaluate('output.startStreaming', 'SYSTEM_MUTATION').allowed).toBe(false);
  });
});
