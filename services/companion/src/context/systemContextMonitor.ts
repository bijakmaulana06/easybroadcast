import { EventEmitter } from 'node:events';
import type {
  AudioListSourcesResponse,
  AudioSourceInfo,
  DeviceListResponse,
  ObsConfiguredDevice,
  ObsEventPayload,
  ObsGetPluginStatusResponse,
  OsDeviceDescriptor,
  OutputGetStatusResponse,
  RecordingStatus,
  SceneInfo,
  SceneItemInfo,
  SceneListResponse,
  SourceListForSceneResponse,
  SourceListResponse,
  SourceSummary,
  StreamingStatus,
  SystemGetStatusResponse,
  SystemGetTelemetryResponse,
  SystemPingRequest,
  SystemPingResponse,
  VirtualCamStatus,
} from '@easybroadcast/contracts';
import type { CommandEngine, ExecuteCommandOptions } from '../engine/commandEngine.js';
import { COMMAND_TIERS } from '../engine/permissionPolicy.js';
import type {
  ConnectionStatusSnapshot,
  ObsConnectionSupervisor,
} from '../runtime/connectionSupervisor.js';

export type FieldAvailability = 'AVAILABLE' | 'UNAVAILABLE' | 'UNSUPPORTED' | 'STALE';

export interface TrackedField<T> {
  value: T | null;
  status: FieldAvailability;
  updatedAtMs: number | null;
  reason?: string;
}

export interface UnifiedTelemetryContext {
  obsVersion: TrackedField<string>;
  activeFps: TrackedField<number>;
  totalRenderedFrames: TrackedField<number>;
  laggedRenderedFrames: TrackedField<number>;
  cpuUsagePercent: TrackedField<number>;
  processResidentBytes: TrackedField<number>;
  physicalCores: TrackedField<number>;
  systemTotalMemoryBytes: TrackedField<number>;
  systemAvailableMemoryBytes: TrackedField<number>;
  gpuUsagePercent: TrackedField<number>;
}

export interface UnifiedProductionContext {
  connection: ConnectionStatusSnapshot;
  activeScene: TrackedField<string>;
  scenes: TrackedField<SceneInfo[]>;
  sources: TrackedField<SourceSummary[]>;
  sceneItemsByScene: Record<string, TrackedField<SceneItemInfo[]>>;
  audioSources: TrackedField<AudioSourceInfo[]>;
  streaming: TrackedField<StreamingStatus>;
  recording: TrackedField<RecordingStatus>;
  virtualCam: TrackedField<VirtualCamStatus>;
  osDevices: TrackedField<OsDeviceDescriptor[]>;
  obsConfiguredDevices: TrackedField<ObsConfiguredDevice[]>;
  telemetry: UnifiedTelemetryContext;
}

export interface SystemContextMonitorOptions {
  supervisor: ObsConnectionSupervisor;
  engine: CommandEngine;
  pollIntervalMs?: number;
  staleTtlMs?: number;
  clock?: () => number;
}

function unavail<T>(reason = 'Not yet queried'): TrackedField<T> {
  return { value: null, status: 'UNAVAILABLE', updatedAtMs: null, reason };
}

function avail<T>(value: T, ts: number): TrackedField<T> {
  return { value, status: 'AVAILABLE', updatedAtMs: ts };
}

function fromNullable<T>(value: T | null, ts: number, nullReason: string): TrackedField<T> {
  if (value === null) {
    return { value: null, status: 'UNAVAILABLE', updatedAtMs: ts, reason: nullReason };
  }
  return avail(value, ts);
}

function markStaleField<T>(field: TrackedField<T>, reason: string): TrackedField<T> {
  if (field.status !== 'AVAILABLE') {
    return field;
  }
  return {
    value: field.value,
    status: 'STALE',
    updatedAtMs: field.updatedAtMs,
    reason,
  };
}

export function registerSystemCommands(engine: CommandEngine): void {
  engine.registry.register<SystemPingRequest, SystemPingResponse>({
    command: 'system.ping',
    tier: COMMAND_TIERS['system.ping'],
    execute: (payload, ctx) =>
      ctx.supervisor.request('system.ping', payload, {
        correlationId: ctx.correlationId,
        signal: ctx.signal,
        timeoutMs: ctx.timeoutMs,
      }),
  });

  engine.registry.register<Record<string, never>, SystemGetStatusResponse>({
    command: 'system.getStatus',
    tier: COMMAND_TIERS['system.getStatus'],
    execute: (_payload, ctx) =>
      ctx.supervisor.request(
        'system.getStatus',
        {},
        {
          correlationId: ctx.correlationId,
          signal: ctx.signal,
          timeoutMs: ctx.timeoutMs,
        },
      ),
  });

  engine.registry.register<Record<string, never>, ObsGetPluginStatusResponse>({
    command: 'obs.getPluginStatus',
    tier: COMMAND_TIERS['obs.getPluginStatus'],
    execute: (_payload, ctx) =>
      ctx.supervisor.request(
        'obs.getPluginStatus',
        {},
        {
          correlationId: ctx.correlationId,
          signal: ctx.signal,
          timeoutMs: ctx.timeoutMs,
        },
      ),
  });

  engine.registry.register<Record<string, never>, SystemGetTelemetryResponse>({
    command: 'system.getTelemetry',
    tier: COMMAND_TIERS['system.getTelemetry'],
    execute: (_payload, ctx) =>
      ctx.supervisor.request(
        'system.getTelemetry',
        {},
        {
          correlationId: ctx.correlationId,
          signal: ctx.signal,
          timeoutMs: ctx.timeoutMs,
        },
      ),
  });
}

/**
 * Maintains a unified, freshness-tracked snapshot of OBS production state & system telemetry.
 * Combines real-time signed `obs.event` updates with bounded fallback polling and explicit
 * `AVAILABLE | UNAVAILABLE | UNSUPPORTED | STALE` per-field status tracking.
 */
export class SystemContextMonitor extends EventEmitter {
  private readonly supervisor: ObsConnectionSupervisor;
  private readonly engine: CommandEngine;
  private readonly pollIntervalMs: number;
  private readonly staleTtlMs: number;
  private readonly now: () => number;

  private pollTimer: ReturnType<typeof setInterval> | null = null;
  private refreshPromise: Promise<UnifiedProductionContext> | null = null;
  private started = false;
  private context: UnifiedProductionContext;

  private readonly onStateChange = (snap: ConnectionStatusSnapshot) => {
    this.context.connection = snap;
    if (snap.state === 'AUTHENTICATED') {
      void this.refreshAll();
    } else {
      this.markAllStale(`OBS connection state is ${snap.state}`);
      this.emit('contextUpdated', this.getContext());
    }
  };

  private readonly onObsEvent = (ev: ObsEventPayload) => {
    void this.handleObsEvent(ev);
  };

  constructor(opts: SystemContextMonitorOptions) {
    super();
    this.supervisor = opts.supervisor;
    this.engine = opts.engine;
    this.pollIntervalMs = opts.pollIntervalMs ?? 2_000;
    this.staleTtlMs = opts.staleTtlMs ?? 6_000;
    this.now = opts.clock ?? (() => Date.now());

    if (!this.engine.registry.has('system.getTelemetry')) {
      registerSystemCommands(this.engine);
    }

    this.context = this.createInitialContext();
  }

  private createInitialContext(): UnifiedProductionContext {
    return {
      connection: this.supervisor.getStatusSnapshot(),
      activeScene: unavail(),
      scenes: unavail(),
      sources: unavail(),
      sceneItemsByScene: {},
      audioSources: unavail(),
      streaming: unavail(),
      recording: unavail(),
      virtualCam: unavail(),
      osDevices: unavail(),
      obsConfiguredDevices: unavail(),
      telemetry: {
        obsVersion: unavail(),
        activeFps: unavail(),
        totalRenderedFrames: unavail(),
        laggedRenderedFrames: unavail(),
        cpuUsagePercent: unavail(),
        processResidentBytes: unavail(),
        physicalCores: unavail(),
        systemTotalMemoryBytes: unavail(),
        systemAvailableMemoryBytes: unavail(),
        gpuUsagePercent: {
          value: null,
          status: 'UNSUPPORTED',
          updatedAtMs: null,
          reason: 'OBS C API does not expose cross-vendor GPU utilization',
        },
      },
    };
  }

  start(): void {
    if (this.started) {
      return;
    }
    this.started = true;
    this.supervisor.on('stateChange', this.onStateChange);
    this.supervisor.on('obsEvent', this.onObsEvent);

    if (this.supervisor.getStatusSnapshot().state === 'AUTHENTICATED') {
      void this.refreshAll();
    }

    if (this.pollIntervalMs > 0) {
      this.pollTimer = setInterval(() => {
        if (this.supervisor.getStatusSnapshot().state === 'AUTHENTICATED') {
          if (!this.supervisor.checkStaleSession()) {
            void this.refreshAll();
          }
        } else {
          this.checkStaleness();
        }
      }, this.pollIntervalMs);
      this.pollTimer.unref?.();
    }
  }

  stop(): void {
    if (!this.started) {
      return;
    }
    this.started = false;
    this.supervisor.off('stateChange', this.onStateChange);
    this.supervisor.off('obsEvent', this.onObsEvent);
    if (this.pollTimer) {
      clearInterval(this.pollTimer);
      this.pollTimer = null;
    }
  }

  getContext(): UnifiedProductionContext {
    this.context.connection = this.supervisor.getStatusSnapshot();
    return structuredClone(this.context);
  }

  getTelemetry(options?: ExecuteCommandOptions): Promise<SystemGetTelemetryResponse> {
    return this.engine.executeOrThrow('system.getTelemetry', {}, options);
  }

  async refreshAll(): Promise<UnifiedProductionContext> {
    if (this.refreshPromise) {
      return this.refreshPromise;
    }
    if (this.supervisor.getStatusSnapshot().state !== 'AUTHENTICATED') {
      this.markAllStale('OBS is not connected');
      this.emit('contextUpdated', this.getContext());
      return this.getContext();
    }

    this.refreshPromise = (async () => {
      try {
        await Promise.all([
          this.refreshScenes(),
          this.refreshSources(),
          this.refreshAudio(),
          this.refreshOutputs(),
          this.refreshTelemetry(),
        ]);
        await this.refreshDevices();
        const snap = this.getContext();
        this.emit('contextUpdated', snap);
        return snap;
      } finally {
        this.refreshPromise = null;
      }
    })();
    return this.refreshPromise;
  }

  private async refreshScenes(): Promise<void> {
    const res = await this.engine.execute<Record<string, never>, SceneListResponse>(
      'scene.list',
      {},
    );
    if (!res.ok || !res.data) {
      this.context.scenes = markStaleField(
        this.context.scenes,
        res.error?.message ?? 'Refresh failed',
      );
      this.context.activeScene = markStaleField(
        this.context.activeScene,
        res.error?.message ?? 'Refresh failed',
      );
      return;
    }
    const ts = this.now();
    this.context.scenes = avail(res.data.scenes, ts);
    this.context.activeScene = fromNullable(
      res.data.activeSceneName,
      ts,
      'No active scene reported by OBS',
    );
    if (res.data.activeSceneName) {
      await this.refreshSceneItems(res.data.activeSceneName);
    }
  }

  private async refreshSceneItems(sceneName: string): Promise<void> {
    const res = await this.engine.execute<{ sceneName: string }, SourceListForSceneResponse>(
      'source.listForScene',
      { sceneName },
    );
    if (!res.ok || !res.data) {
      const existing = this.context.sceneItemsByScene[sceneName];
      if (existing) {
        this.context.sceneItemsByScene[sceneName] = markStaleField(
          existing,
          res.error?.message ?? 'Refresh failed',
        );
      }
      return;
    }
    this.context.sceneItemsByScene[sceneName] = avail(res.data.items, this.now());
  }

  private async refreshSources(): Promise<void> {
    const res = await this.engine.execute<Record<string, never>, SourceListResponse>(
      'source.list',
      {},
    );
    if (!res.ok || !res.data) {
      this.context.sources = markStaleField(
        this.context.sources,
        res.error?.message ?? 'Refresh failed',
      );
      return;
    }
    this.context.sources = avail(res.data.sources, this.now());
  }

  private async refreshAudio(): Promise<void> {
    const res = await this.engine.execute<Record<string, never>, AudioListSourcesResponse>(
      'audio.listSources',
      {},
    );
    if (!res.ok || !res.data) {
      this.context.audioSources = markStaleField(
        this.context.audioSources,
        res.error?.message ?? 'Refresh failed',
      );
      return;
    }
    this.context.audioSources = avail(res.data.sources, this.now());
  }

  private async refreshOutputs(): Promise<void> {
    const res = await this.engine.execute<Record<string, never>, OutputGetStatusResponse>(
      'output.getStatus',
      {},
    );
    if (!res.ok || !res.data) {
      const msg = res.error?.message ?? 'Refresh failed';
      this.context.streaming = markStaleField(this.context.streaming, msg);
      this.context.recording = markStaleField(this.context.recording, msg);
      this.context.virtualCam = markStaleField(this.context.virtualCam, msg);
      return;
    }
    const ts = this.now();
    this.context.streaming = avail(res.data.streaming, ts);
    this.context.recording = avail(res.data.recording, ts);
    this.context.virtualCam = avail(res.data.virtualCam, ts);
  }

  private async refreshDevices(): Promise<void> {
    const res = await this.engine.execute<Record<string, never>, DeviceListResponse>(
      'device.list',
      {},
    );
    if (!res.ok || !res.data) {
      const msg = res.error?.message ?? 'Refresh failed';
      this.context.osDevices = markStaleField(this.context.osDevices, msg);
      this.context.obsConfiguredDevices = markStaleField(this.context.obsConfiguredDevices, msg);
      return;
    }
    const ts = this.now();
    this.context.osDevices = avail(res.data.osDevices, ts);
    this.context.obsConfiguredDevices = avail(res.data.obsConfiguredDevices, ts);
  }

  private async refreshTelemetry(): Promise<void> {
    const res = await this.engine.execute<Record<string, never>, SystemGetTelemetryResponse>(
      'system.getTelemetry',
      {},
    );
    if (!res.ok || !res.data) {
      const msg = res.error?.message ?? 'Telemetry refresh failed';
      this.context.telemetry.obsVersion = markStaleField(this.context.telemetry.obsVersion, msg);
      this.context.telemetry.activeFps = markStaleField(this.context.telemetry.activeFps, msg);
      this.context.telemetry.totalRenderedFrames = markStaleField(
        this.context.telemetry.totalRenderedFrames,
        msg,
      );
      this.context.telemetry.laggedRenderedFrames = markStaleField(
        this.context.telemetry.laggedRenderedFrames,
        msg,
      );
      this.context.telemetry.cpuUsagePercent = markStaleField(
        this.context.telemetry.cpuUsagePercent,
        msg,
      );
      this.context.telemetry.processResidentBytes = markStaleField(
        this.context.telemetry.processResidentBytes,
        msg,
      );
      this.context.telemetry.physicalCores = markStaleField(
        this.context.telemetry.physicalCores,
        msg,
      );
      this.context.telemetry.systemTotalMemoryBytes = markStaleField(
        this.context.telemetry.systemTotalMemoryBytes,
        msg,
      );
      this.context.telemetry.systemAvailableMemoryBytes = markStaleField(
        this.context.telemetry.systemAvailableMemoryBytes,
        msg,
      );
      return;
    }
    const ts = this.now();
    const d = res.data;
    this.context.telemetry.obsVersion = fromNullable(d.obsVersion, ts, 'OBS version unavailable');
    this.context.telemetry.activeFps = fromNullable(d.activeFps, ts, 'Active FPS unavailable');
    this.context.telemetry.totalRenderedFrames = fromNullable(
      d.totalRenderedFrames,
      ts,
      'Rendered frame count unavailable',
    );
    this.context.telemetry.laggedRenderedFrames = fromNullable(
      d.laggedRenderedFrames,
      ts,
      'Lagged frame count unavailable',
    );
    this.context.telemetry.cpuUsagePercent = fromNullable(
      d.cpuUsagePercent,
      ts,
      'CPU usage unavailable',
    );
    this.context.telemetry.processResidentBytes = fromNullable(
      d.processResidentBytes,
      ts,
      'Resident memory unavailable',
    );
    this.context.telemetry.physicalCores = fromNullable(
      d.physicalCores,
      ts,
      'Core count unavailable',
    );
    this.context.telemetry.systemTotalMemoryBytes = fromNullable(
      d.systemTotalMemoryBytes,
      ts,
      'System total memory unavailable',
    );
    this.context.telemetry.systemAvailableMemoryBytes = fromNullable(
      d.systemAvailableMemoryBytes,
      ts,
      'System available memory unavailable',
    );
  }

  private async handleObsEvent(ev: ObsEventPayload): Promise<void> {
    const ts = this.now();
    switch (ev.eventType) {
      case 'scene.changed': {
        const sceneName = ev.data['sceneName'];
        if (typeof sceneName === 'string') {
          this.context.activeScene = avail(sceneName, ts);
        }
        await this.refreshScenes();
        break;
      }
      case 'scene.listChanged':
        await this.refreshScenes();
        break;
      case 'source.changed':
      case 'source.visibilityChanged':
        await this.refreshSources();
        if (typeof this.context.activeScene.value === 'string') {
          await this.refreshSceneItems(this.context.activeScene.value);
        }
        break;
      case 'audio.volumeChanged':
      case 'audio.muteChanged':
        await this.refreshAudio();
        break;
      case 'output.streamingStarted':
      case 'output.streamingStopped':
      case 'output.recordingStarted':
      case 'output.recordingStopped':
      case 'output.virtualCamStarted':
      case 'output.virtualCamStopped':
        await this.refreshOutputs();
        break;
      case 'device.availabilityChanged':
        await this.refreshDevices();
        break;
      case 'obs.exiting':
        this.markAllStale('OBS is exiting');
        break;
    }
    this.emit('contextUpdated', this.getContext());
  }

  private checkStaleness(): void {
    const cutoff = this.now() - this.staleTtlMs;
    let changed = false;
    const check = <T>(f: TrackedField<T>): TrackedField<T> => {
      if (f.status === 'AVAILABLE' && f.updatedAtMs !== null && f.updatedAtMs < cutoff) {
        changed = true;
        return markStaleField(f, 'Stale TTL exceeded while OBS offline');
      }
      return f;
    };
    this.context.activeScene = check(this.context.activeScene);
    this.context.scenes = check(this.context.scenes);
    this.context.sources = check(this.context.sources);
    this.context.audioSources = check(this.context.audioSources);
    this.context.streaming = check(this.context.streaming);
    this.context.recording = check(this.context.recording);
    this.context.virtualCam = check(this.context.virtualCam);
    this.context.osDevices = check(this.context.osDevices);
    this.context.obsConfiguredDevices = check(this.context.obsConfiguredDevices);
    if (changed) {
      this.emit('contextUpdated', this.getContext());
    }
  }

  private markAllStale(reason: string): void {
    this.context.activeScene = markStaleField(this.context.activeScene, reason);
    this.context.scenes = markStaleField(this.context.scenes, reason);
    this.context.sources = markStaleField(this.context.sources, reason);
    for (const key of Object.keys(this.context.sceneItemsByScene)) {
      const entry = this.context.sceneItemsByScene[key];
      if (entry) {
        this.context.sceneItemsByScene[key] = markStaleField(entry, reason);
      }
    }
    this.context.audioSources = markStaleField(this.context.audioSources, reason);
    this.context.streaming = markStaleField(this.context.streaming, reason);
    this.context.recording = markStaleField(this.context.recording, reason);
    this.context.virtualCam = markStaleField(this.context.virtualCam, reason);
    this.context.osDevices = markStaleField(this.context.osDevices, reason);
    this.context.obsConfiguredDevices = markStaleField(this.context.obsConfiguredDevices, reason);
    this.context.telemetry.obsVersion = markStaleField(this.context.telemetry.obsVersion, reason);
    this.context.telemetry.activeFps = markStaleField(this.context.telemetry.activeFps, reason);
    this.context.telemetry.totalRenderedFrames = markStaleField(
      this.context.telemetry.totalRenderedFrames,
      reason,
    );
    this.context.telemetry.laggedRenderedFrames = markStaleField(
      this.context.telemetry.laggedRenderedFrames,
      reason,
    );
    this.context.telemetry.cpuUsagePercent = markStaleField(
      this.context.telemetry.cpuUsagePercent,
      reason,
    );
    this.context.telemetry.processResidentBytes = markStaleField(
      this.context.telemetry.processResidentBytes,
      reason,
    );
    this.context.telemetry.physicalCores = markStaleField(
      this.context.telemetry.physicalCores,
      reason,
    );
    this.context.telemetry.systemTotalMemoryBytes = markStaleField(
      this.context.telemetry.systemTotalMemoryBytes,
      reason,
    );
    this.context.telemetry.systemAvailableMemoryBytes = markStaleField(
      this.context.telemetry.systemAvailableMemoryBytes,
      reason,
    );
  }
}
