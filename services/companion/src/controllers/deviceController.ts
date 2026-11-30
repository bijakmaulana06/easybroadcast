import type { DeviceListResponse } from '@easybroadcast/contracts';
import type { CommandEngine, ExecuteCommandOptions } from '../engine/commandEngine.js';
import { COMMAND_TIERS } from '../engine/permissionPolicy.js';

export class DeviceController {
  private readonly engine: CommandEngine;

  constructor(engine: CommandEngine) {
    this.engine = engine;
    this.registerCommands();
  }

  private registerCommands(): void {
    this.engine.registry.register<Record<string, never>, DeviceListResponse>({
      command: 'device.list',
      tier: COMMAND_TIERS['device.list'],
      execute: (_payload, ctx) =>
        ctx.supervisor.request(
          'device.list',
          {},
          {
            correlationId: ctx.correlationId,
            signal: ctx.signal,
            timeoutMs: ctx.timeoutMs,
          },
        ),
    });
  }

  listDevices(options?: ExecuteCommandOptions): Promise<DeviceListResponse> {
    return this.engine.executeOrThrow('device.list', {}, options);
  }
}
