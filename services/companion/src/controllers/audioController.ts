import type {
  AudioListDevicesResponse,
  AudioListSourcesResponse,
  AudioSetMuteRequest,
  AudioSetMuteResponse,
  AudioSetVolumeRequest,
  AudioSetVolumeResponse,
  AudioSourceInfo,
  SourceTargetRequest,
} from '@easybroadcast/contracts';
import type { CommandEngine, ExecuteCommandOptions } from '../engine/commandEngine.js';
import { COMMAND_TIERS } from '../engine/permissionPolicy.js';
import { IpcClientError } from '../ipc/obsIpcClient.js';

export class AudioController {
  private readonly engine: CommandEngine;

  constructor(engine: CommandEngine) {
    this.engine = engine;
    this.registerCommands();
  }

  private registerCommands(): void {
    this.engine.registry.register<Record<string, never>, AudioListSourcesResponse>({
      command: 'audio.listSources',
      tier: COMMAND_TIERS['audio.listSources'],
      execute: (_payload, ctx) =>
        ctx.supervisor.request(
          'audio.listSources',
          {},
          {
            correlationId: ctx.correlationId,
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        ),
    });

    this.engine.registry.register<SourceTargetRequest, AudioSourceInfo>({
      command: 'audio.getSource',
      tier: COMMAND_TIERS['audio.getSource'],
      execute: (payload, ctx) =>
        ctx.supervisor.request('audio.getSource', payload, {
          correlationId: ctx.correlationId,
          signal: ctx.signal,
          timeoutMs: ctx.timeoutMs,
        }),
    });

    this.engine.registry.register<AudioSetVolumeRequest, AudioSetVolumeResponse>({
      command: 'audio.setVolume',
      tier: COMMAND_TIERS['audio.setVolume'],
      validateTarget: async (payload, ctx) => {
        const list = await ctx.supervisor.request<Record<string, never>, AudioListSourcesResponse>(
          'audio.listSources',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        const match = list.sources.find(
          (s) =>
            (payload.sourceName !== undefined && s.name === payload.sourceName) ||
            (payload.sourceUuid !== undefined && s.uuid === payload.sourceUuid),
        );
        if (!match) {
          throw new IpcClientError(
            'TARGET_NOT_FOUND',
            `Audio source not found: ${payload.sourceName ?? payload.sourceUuid ?? 'unknown'}`,
            false,
          );
        }
      },
      execute: (payload, ctx) =>
        ctx.supervisor.request('audio.setVolume', payload, {
          correlationId: ctx.correlationId,
          signal: ctx.signal,
          timeoutMs: ctx.timeoutMs,
        }),
      verifyState: async (payload, result, ctx) => {
        if (!result.verified) {
          return 'Native backend did not verify volume change';
        }
        const readBack = await ctx.supervisor.request<SourceTargetRequest, AudioSourceInfo>(
          'audio.getSource',
          { sourceUuid: result.uuid },
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        if (
          payload.volumeMul !== undefined &&
          Math.abs(readBack.volumeMul - payload.volumeMul) > 0.02
        ) {
          return `Volume mul mismatch: expected ~${payload.volumeMul}, got ${readBack.volumeMul}`;
        }
        if (
          payload.volumeDb !== undefined &&
          payload.volumeDb > -99 &&
          Math.abs(readBack.volumeDb - payload.volumeDb) > 0.5
        ) {
          return `Volume dB mismatch: expected ~${payload.volumeDb}, got ${readBack.volumeDb}`;
        }
        return true;
      },
    });

    this.engine.registry.register<AudioSetMuteRequest, AudioSetMuteResponse>({
      command: 'audio.setMute',
      tier: COMMAND_TIERS['audio.setMute'],
      validateTarget: async (payload, ctx) => {
        const list = await ctx.supervisor.request<Record<string, never>, AudioListSourcesResponse>(
          'audio.listSources',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        const match = list.sources.find(
          (s) =>
            (payload.sourceName !== undefined && s.name === payload.sourceName) ||
            (payload.sourceUuid !== undefined && s.uuid === payload.sourceUuid),
        );
        if (!match) {
          throw new IpcClientError(
            'TARGET_NOT_FOUND',
            `Audio source not found: ${payload.sourceName ?? payload.sourceUuid ?? 'unknown'}`,
            false,
          );
        }
      },
      execute: (payload, ctx) =>
        ctx.supervisor.request('audio.setMute', payload, {
          correlationId: ctx.correlationId,
          signal: ctx.signal,
          timeoutMs: ctx.timeoutMs,
        }),
      verifyState: async (payload, result, ctx) => {
        if (!result.verified) {
          return 'Native backend did not verify mute change';
        }
        const readBack = await ctx.supervisor.request<SourceTargetRequest, AudioSourceInfo>(
          'audio.getSource',
          { sourceUuid: result.uuid },
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        if (readBack.muted !== payload.muted) {
          return `Mute state mismatch: expected ${payload.muted}, got ${readBack.muted}`;
        }
        return true;
      },
    });

    this.engine.registry.register<Record<string, never>, AudioListDevicesResponse>({
      command: 'audio.listDevices',
      tier: COMMAND_TIERS['audio.listDevices'],
      execute: (_payload, ctx) =>
        ctx.supervisor.request(
          'audio.listDevices',
          {},
          {
            correlationId: ctx.correlationId,
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        ),
    });
  }

  listAudioSources(options?: ExecuteCommandOptions): Promise<AudioListSourcesResponse> {
    return this.engine.executeOrThrow('audio.listSources', {}, options);
  }

  getAudioSource(
    target: SourceTargetRequest,
    options?: ExecuteCommandOptions,
  ): Promise<AudioSourceInfo> {
    return this.engine.executeOrThrow('audio.getSource', target, options);
  }

  setVolume(
    req: AudioSetVolumeRequest,
    options?: ExecuteCommandOptions,
  ): Promise<AudioSetVolumeResponse> {
    return this.engine.executeOrThrow('audio.setVolume', req, options);
  }

  setMute(
    req: AudioSetMuteRequest,
    options?: ExecuteCommandOptions,
  ): Promise<AudioSetMuteResponse> {
    return this.engine.executeOrThrow('audio.setMute', req, options);
  }

  listAudioDevices(options?: ExecuteCommandOptions): Promise<AudioListDevicesResponse> {
    return this.engine.executeOrThrow('audio.listDevices', {}, options);
  }
}
