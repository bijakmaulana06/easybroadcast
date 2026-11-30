import type {
  SourceGetInfoResponse,
  SourceGetVisibilityRequest,
  SourceGetVisibilityResponse,
  SourceListForSceneRequest,
  SourceListForSceneResponse,
  SourceListResponse,
  SourceSetVisibilityRequest,
  SourceSetVisibilityResponse,
  SourceTargetRequest,
} from '@easybroadcast/contracts';
import type { CommandEngine, ExecuteCommandOptions } from '../engine/commandEngine.js';
import { COMMAND_TIERS } from '../engine/permissionPolicy.js';
import { IpcClientError } from '../ipc/obsIpcClient.js';

export class SourceController {
  private readonly engine: CommandEngine;

  constructor(engine: CommandEngine) {
    this.engine = engine;
    this.registerCommands();
  }

  private registerCommands(): void {
    this.engine.registry.register<Record<string, never>, SourceListResponse>({
      command: 'source.list',
      tier: COMMAND_TIERS['source.list'],
      execute: (_payload, ctx) =>
        ctx.supervisor.request(
          'source.list',
          {},
          {
            correlationId: ctx.correlationId,
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        ),
    });

    this.engine.registry.register<SourceTargetRequest, SourceGetInfoResponse>({
      command: 'source.getInfo',
      tier: COMMAND_TIERS['source.getInfo'],
      execute: (payload, ctx) =>
        ctx.supervisor.request('source.getInfo', payload, {
          correlationId: ctx.correlationId,
          signal: ctx.signal,
          timeoutMs: ctx.timeoutMs,
        }),
    });

    this.engine.registry.register<SourceListForSceneRequest, SourceListForSceneResponse>({
      command: 'source.listForScene',
      tier: COMMAND_TIERS['source.listForScene'],
      execute: (payload, ctx) =>
        ctx.supervisor.request('source.listForScene', payload, {
          correlationId: ctx.correlationId,
          signal: ctx.signal,
          timeoutMs: ctx.timeoutMs,
        }),
    });

    this.engine.registry.register<SourceGetVisibilityRequest, SourceGetVisibilityResponse>({
      command: 'source.getVisibility',
      tier: COMMAND_TIERS['source.getVisibility'],
      execute: (payload, ctx) =>
        ctx.supervisor.request('source.getVisibility', payload, {
          correlationId: ctx.correlationId,
          signal: ctx.signal,
          timeoutMs: ctx.timeoutMs,
        }),
    });

    this.engine.registry.register<SourceSetVisibilityRequest, SourceSetVisibilityResponse>({
      command: 'source.setVisibility',
      tier: COMMAND_TIERS['source.setVisibility'],
      validateTarget: async (payload, ctx) => {
        const sceneItems = await ctx.supervisor.request<
          SourceListForSceneRequest,
          SourceListForSceneResponse
        >(
          'source.listForScene',
          { sceneName: payload.sceneName },
          {
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        );
        const match = sceneItems.items.find(
          (item) =>
            (payload.sceneItemId !== undefined && item.sceneItemId === payload.sceneItemId) ||
            (payload.sourceName !== undefined && item.sourceName === payload.sourceName),
        );
        if (!match) {
          throw new IpcClientError(
            'TARGET_NOT_FOUND',
            `Scene item not found in scene "${payload.sceneName}": ${payload.sourceName ?? payload.sceneItemId ?? 'unknown'}`,
            false,
          );
        }
      },
      execute: (payload, ctx) =>
        ctx.supervisor.request('source.setVisibility', payload, {
          correlationId: ctx.correlationId,
          signal: ctx.signal,
          timeoutMs: ctx.timeoutMs,
        }),
      verifyState: async (payload, result, ctx) => {
        if (!result.verified) {
          return 'Native backend did not verify visibility change';
        }
        const readBack = await ctx.supervisor.request<
          SourceGetVisibilityRequest,
          SourceGetVisibilityResponse
        >(
          'source.getVisibility',
          { sceneName: payload.sceneName, sceneItemId: result.sceneItemId },
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        if (readBack.visible !== payload.visible) {
          return `Visibility mismatch: expected ${payload.visible}, got ${readBack.visible}`;
        }
        return true;
      },
    });
  }

  listSources(options?: ExecuteCommandOptions): Promise<SourceListResponse> {
    return this.engine.executeOrThrow('source.list', {}, options);
  }

  getSourceInfo(
    target: SourceTargetRequest,
    options?: ExecuteCommandOptions,
  ): Promise<SourceGetInfoResponse> {
    return this.engine.executeOrThrow('source.getInfo', target, options);
  }

  listSourcesForScene(
    target: SourceListForSceneRequest,
    options?: ExecuteCommandOptions,
  ): Promise<SourceListForSceneResponse> {
    return this.engine.executeOrThrow('source.listForScene', target, options);
  }

  getVisibility(
    req: SourceGetVisibilityRequest,
    options?: ExecuteCommandOptions,
  ): Promise<SourceGetVisibilityResponse> {
    return this.engine.executeOrThrow('source.getVisibility', req, options);
  }

  setVisibility(
    req: SourceSetVisibilityRequest,
    options?: ExecuteCommandOptions,
  ): Promise<SourceSetVisibilityResponse> {
    return this.engine.executeOrThrow('source.setVisibility', req, options);
  }
}
