import type {
  SceneGetActiveResponse,
  SceneListResponse,
  SceneSwitchRequest,
  SceneSwitchResponse,
} from '@easybroadcast/contracts';
import type { CommandEngine, ExecuteCommandOptions } from '../engine/commandEngine.js';
import { COMMAND_TIERS } from '../engine/permissionPolicy.js';
import { IpcClientError } from '../ipc/obsIpcClient.js';

export class SceneController {
  private readonly engine: CommandEngine;

  constructor(engine: CommandEngine) {
    this.engine = engine;
    this.registerCommands();
  }

  private registerCommands(): void {
    this.engine.registry.register<Record<string, never>, SceneListResponse>({
      command: 'scene.list',
      tier: COMMAND_TIERS['scene.list'],
      execute: (_payload, ctx) =>
        ctx.supervisor.request(
          'scene.list',
          {},
          {
            correlationId: ctx.correlationId,
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        ),
    });

    this.engine.registry.register<Record<string, never>, SceneGetActiveResponse>({
      command: 'scene.getActive',
      tier: COMMAND_TIERS['scene.getActive'],
      execute: (_payload, ctx) =>
        ctx.supervisor.request(
          'scene.getActive',
          {},
          {
            correlationId: ctx.correlationId,
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        ),
    });

    this.engine.registry.register<SceneSwitchRequest, SceneSwitchResponse>({
      command: 'scene.switch',
      tier: COMMAND_TIERS['scene.switch'],
      validateTarget: async (payload, ctx) => {
        const list = await ctx.supervisor.request<Record<string, never>, SceneListResponse>(
          'scene.list',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        const match = list.scenes.find(
          (s) =>
            (payload.sceneName !== undefined && s.name === payload.sceneName) ||
            (payload.sceneUuid !== undefined && s.uuid === payload.sceneUuid),
        );
        if (!match) {
          throw new IpcClientError(
            'TARGET_NOT_FOUND',
            `Scene not found: ${payload.sceneName ?? payload.sceneUuid ?? 'unknown'}`,
            false,
          );
        }
      },
      execute: (payload, ctx) =>
        ctx.supervisor.request('scene.switch', payload, {
          correlationId: ctx.correlationId,
          signal: ctx.signal,
          timeoutMs: ctx.timeoutMs,
        }),
      verifyState: async (payload, result, ctx) => {
        if (!result.verified) {
          return 'Native backend did not verify scene switch';
        }
        const active = await ctx.supervisor.request<Record<string, never>, SceneGetActiveResponse>(
          'scene.getActive',
          {},
          { signal: ctx.signal, timeoutMs: ctx.timeoutMs },
        );
        if (payload.sceneName !== undefined && active.name !== payload.sceneName) {
          return `Active scene mismatch: expected ${payload.sceneName}, got ${active.name ?? 'null'}`;
        }
        if (payload.sceneUuid !== undefined && active.uuid !== payload.sceneUuid) {
          return `Active scene UUID mismatch: expected ${payload.sceneUuid}, got ${active.uuid ?? 'null'}`;
        }
        return true;
      },
    });
  }

  listScenes(options?: ExecuteCommandOptions): Promise<SceneListResponse> {
    return this.engine.executeOrThrow('scene.list', {}, options);
  }

  getActiveScene(options?: ExecuteCommandOptions): Promise<SceneGetActiveResponse> {
    return this.engine.executeOrThrow('scene.getActive', {}, options);
  }

  switchScene(
    target: SceneSwitchRequest,
    options?: ExecuteCommandOptions,
  ): Promise<SceneSwitchResponse> {
    return this.engine.executeOrThrow('scene.switch', target, options);
  }
}
