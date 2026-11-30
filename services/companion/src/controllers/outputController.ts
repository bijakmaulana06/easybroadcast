import type {
  OutputGetStatusResponse,
  OutputRecordingChangeResponse,
  OutputStreamingChangeResponse,
  OutputVirtualCamChangeResponse,
} from '@easybroadcast/contracts';
import type { CommandEngine, ExecuteCommandOptions } from '../engine/commandEngine.js';
import { COMMAND_TIERS } from '../engine/permissionPolicy.js';
import { IpcClientError } from '../ipc/obsIpcClient.js';

export class OutputController {
  private readonly engine: CommandEngine;

  constructor(engine: CommandEngine) {
    this.engine = engine;
    this.registerCommands();
  }

  private registerCommands(): void {
    this.engine.registry.register<Record<string, never>, OutputGetStatusResponse>({
      command: 'output.getStatus',
      tier: COMMAND_TIERS['output.getStatus'],
      execute: (_payload, ctx) =>
        ctx.supervisor.request(
          'output.getStatus',
          {},
          {
            correlationId: ctx.correlationId,
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        ),
    });

    this.engine.registry.register<Record<string, never>, OutputStreamingChangeResponse>({
      command: 'output.startStreaming',
      tier: COMMAND_TIERS['output.startStreaming'],
      defaultTimeoutMs: 10_000,
      validateTarget: async (_payload, ctx) => {
        const status = await ctx.supervisor.request<Record<string, never>, OutputGetStatusResponse>(
          'output.getStatus',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        if (status.streaming.active || status.streaming.starting) {
          throw new IpcClientError(
            'CONFLICT_STATE',
            'Streaming is already active or starting',
            false,
          );
        }
      },
      execute: (_payload, ctx) =>
        ctx.supervisor.request(
          'output.startStreaming',
          {},
          {
            correlationId: ctx.correlationId,
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        ),
      verifyState: async (_payload, result, ctx) => {
        if (!result.verified || !result.active) {
          return 'Streaming start was not verified';
        }
        const status = await ctx.supervisor.request<Record<string, never>, OutputGetStatusResponse>(
          'output.getStatus',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        return status.streaming.active ? true : 'Streaming is not active after start';
      },
    });

    this.engine.registry.register<Record<string, never>, OutputStreamingChangeResponse>({
      command: 'output.stopStreaming',
      tier: COMMAND_TIERS['output.stopStreaming'],
      defaultTimeoutMs: 10_000,
      validateTarget: async (_payload, ctx) => {
        const status = await ctx.supervisor.request<Record<string, never>, OutputGetStatusResponse>(
          'output.getStatus',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        if (!status.streaming.active && !status.streaming.starting) {
          throw new IpcClientError('CONFLICT_STATE', 'Streaming is not active', false);
        }
      },
      execute: (_payload, ctx) =>
        ctx.supervisor.request(
          'output.stopStreaming',
          {},
          {
            correlationId: ctx.correlationId,
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        ),
      verifyState: async (_payload, result, ctx) => {
        if (!result.verified || result.active) {
          return 'Streaming stop was not verified';
        }
        const status = await ctx.supervisor.request<Record<string, never>, OutputGetStatusResponse>(
          'output.getStatus',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        return !status.streaming.active ? true : 'Streaming remained active after stop';
      },
    });

    this.engine.registry.register<Record<string, never>, OutputRecordingChangeResponse>({
      command: 'output.startRecording',
      tier: COMMAND_TIERS['output.startRecording'],
      defaultTimeoutMs: 10_000,
      validateTarget: async (_payload, ctx) => {
        const status = await ctx.supervisor.request<Record<string, never>, OutputGetStatusResponse>(
          'output.getStatus',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        if (status.recording.active || status.recording.starting) {
          throw new IpcClientError(
            'CONFLICT_STATE',
            'Recording is already active or starting',
            false,
          );
        }
      },
      execute: (_payload, ctx) =>
        ctx.supervisor.request(
          'output.startRecording',
          {},
          {
            correlationId: ctx.correlationId,
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        ),
      verifyState: async (_payload, result, ctx) => {
        if (!result.verified || !result.active) {
          return 'Recording start was not verified';
        }
        const status = await ctx.supervisor.request<Record<string, never>, OutputGetStatusResponse>(
          'output.getStatus',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        return status.recording.active ? true : 'Recording is not active after start';
      },
    });

    this.engine.registry.register<Record<string, never>, OutputRecordingChangeResponse>({
      command: 'output.stopRecording',
      tier: COMMAND_TIERS['output.stopRecording'],
      defaultTimeoutMs: 10_000,
      validateTarget: async (_payload, ctx) => {
        const status = await ctx.supervisor.request<Record<string, never>, OutputGetStatusResponse>(
          'output.getStatus',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        if (!status.recording.active && !status.recording.starting) {
          throw new IpcClientError('CONFLICT_STATE', 'Recording is not active', false);
        }
      },
      execute: (_payload, ctx) =>
        ctx.supervisor.request(
          'output.stopRecording',
          {},
          {
            correlationId: ctx.correlationId,
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        ),
      verifyState: async (_payload, result, ctx) => {
        if (!result.verified || result.active) {
          return 'Recording stop was not verified';
        }
        const status = await ctx.supervisor.request<Record<string, never>, OutputGetStatusResponse>(
          'output.getStatus',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        return !status.recording.active ? true : 'Recording remained active after stop';
      },
    });

    this.engine.registry.register<Record<string, never>, OutputVirtualCamChangeResponse>({
      command: 'output.startVirtualCam',
      tier: COMMAND_TIERS['output.startVirtualCam'],
      defaultTimeoutMs: 10_000,
      validateTarget: async (_payload, ctx) => {
        const status = await ctx.supervisor.request<Record<string, never>, OutputGetStatusResponse>(
          'output.getStatus',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        if (status.virtualCam.active) {
          throw new IpcClientError('CONFLICT_STATE', 'Virtual camera is already active', false);
        }
      },
      execute: (_payload, ctx) =>
        ctx.supervisor.request(
          'output.startVirtualCam',
          {},
          {
            correlationId: ctx.correlationId,
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        ),
      verifyState: async (_payload, result, ctx) => {
        if (!result.verified || !result.active) {
          return 'Virtual camera start was not verified';
        }
        const status = await ctx.supervisor.request<Record<string, never>, OutputGetStatusResponse>(
          'output.getStatus',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        return status.virtualCam.active ? true : 'Virtual camera is not active after start';
      },
    });

    this.engine.registry.register<Record<string, never>, OutputVirtualCamChangeResponse>({
      command: 'output.stopVirtualCam',
      tier: COMMAND_TIERS['output.stopVirtualCam'],
      defaultTimeoutMs: 10_000,
      validateTarget: async (_payload, ctx) => {
        const status = await ctx.supervisor.request<Record<string, never>, OutputGetStatusResponse>(
          'output.getStatus',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        if (!status.virtualCam.active) {
          throw new IpcClientError('CONFLICT_STATE', 'Virtual camera is not active', false);
        }
      },
      execute: (_payload, ctx) =>
        ctx.supervisor.request(
          'output.stopVirtualCam',
          {},
          {
            correlationId: ctx.correlationId,
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        ),
      verifyState: async (_payload, result, ctx) => {
        if (!result.verified || result.active) {
          return 'Virtual camera stop was not verified';
        }
        const status = await ctx.supervisor.request<Record<string, never>, OutputGetStatusResponse>(
          'output.getStatus',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        return !status.virtualCam.active ? true : 'Virtual camera remained active after stop';
      },
    });
  }

  getStatus(options?: ExecuteCommandOptions): Promise<OutputGetStatusResponse> {
    return this.engine.executeOrThrow('output.getStatus', {}, options);
  }

  startStreaming(options?: ExecuteCommandOptions): Promise<OutputStreamingChangeResponse> {
    return this.engine.executeOrThrow('output.startStreaming', {}, options);
  }

  stopStreaming(options?: ExecuteCommandOptions): Promise<OutputStreamingChangeResponse> {
    return this.engine.executeOrThrow('output.stopStreaming', {}, options);
  }

  startRecording(options?: ExecuteCommandOptions): Promise<OutputRecordingChangeResponse> {
    return this.engine.executeOrThrow('output.startRecording', {}, options);
  }

  stopRecording(options?: ExecuteCommandOptions): Promise<OutputRecordingChangeResponse> {
    return this.engine.executeOrThrow('output.stopRecording', {}, options);
  }

  startVirtualCam(options?: ExecuteCommandOptions): Promise<OutputVirtualCamChangeResponse> {
    return this.engine.executeOrThrow('output.startVirtualCam', {}, options);
  }

  stopVirtualCam(options?: ExecuteCommandOptions): Promise<OutputVirtualCamChangeResponse> {
    return this.engine.executeOrThrow('output.stopVirtualCam', {}, options);
  }
}
