import type { AllowlistedCommand } from '@easybroadcast/contracts';
import type { ObsConnectionSupervisor } from '../runtime/connectionSupervisor.js';
import type { CommandPermissionTier } from './permissionPolicy.js';

export interface CommandHandlerContext {
  commandId: string;
  correlationId: string;
  supervisor: ObsConnectionSupervisor;
  signal: AbortSignal;
  timeoutMs: number;
}

export interface CommandDefinition<TReq extends object = Record<string, unknown>, TRes = unknown> {
  command: AllowlistedCommand;
  tier: CommandPermissionTier;
  defaultTimeoutMs?: number;
  validateTarget?: (payload: TReq, ctx: CommandHandlerContext) => Promise<void>;
  execute: (payload: TReq, ctx: CommandHandlerContext) => Promise<TRes>;
  verifyState?: (
    payload: TReq,
    result: TRes,
    ctx: CommandHandlerContext,
  ) => Promise<boolean | string>;
}

export class CommandRegistry {
  private readonly handlers = new Map<AllowlistedCommand, CommandDefinition<never, never>>();

  register<TReq extends object, TRes>(definition: CommandDefinition<TReq, TRes>): void {
    this.handlers.set(definition.command, definition as unknown as CommandDefinition<never, never>);
  }

  get<TReq extends object = Record<string, unknown>, TRes = unknown>(
    command: AllowlistedCommand,
  ): CommandDefinition<TReq, TRes> | undefined {
    return this.handlers.get(command) as unknown as CommandDefinition<TReq, TRes> | undefined;
  }

  has(command: AllowlistedCommand): boolean {
    return this.handlers.has(command);
  }

  listCommands(): AllowlistedCommand[] {
    return [...this.handlers.keys()];
  }
}
