import { EventEmitter } from 'node:events';
import {
  COMMAND_SCHEMAS,
  ContractValidator,
  REQUEST_TIMEOUT_MS,
  isAllowlistedCommand,
  randomHex,
  type CommandExecutionRecord,
  type CommandExecutionStage,
  type CommandExecutionStatus,
} from '@easybroadcast/contracts';
import { IpcClientError } from '../ipc/obsIpcClient.js';
import type { ObsConnectionSupervisor } from '../runtime/connectionSupervisor.js';
import { CommandRegistry, type CommandHandlerContext } from './commandRegistry.js';
import { BoundedExecutionLogger } from './executionLogger.js';
import { PermissionPolicyEvaluator, type PermissionPolicy } from './permissionPolicy.js';

export interface ExecuteCommandOptions {
  timeoutMs?: number;
  signal?: AbortSignal;
  correlationId?: string;
}

export interface CommandResult<TRes = unknown> {
  ok: boolean;
  commandId: string;
  correlationId: string;
  command: string;
  status: CommandExecutionStatus;
  stage: CommandExecutionStage;
  durationMs: number;
  data?: TRes;
  error?: {
    code: string;
    message: string;
    retryable: boolean;
  };
  record: CommandExecutionRecord;
}

export class CommandEngineError extends Error {
  readonly code: string;
  readonly retryable: boolean;
  readonly record: CommandExecutionRecord;

  constructor(code: string, message: string, retryable: boolean, record: CommandExecutionRecord) {
    super(message);
    this.name = 'CommandEngineError';
    this.code = code;
    this.retryable = retryable;
    this.record = record;
  }
}

export interface CommandEngineOptions {
  supervisor: ObsConnectionSupervisor;
  registry?: CommandRegistry;
  validator?: ContractValidator;
  logger?: BoundedExecutionLogger;
  permissionPolicy?: PermissionPolicyEvaluator;
  defaultTimeoutMs?: number;
  clock?: () => number;
}

/**
 * Deterministic Phase 1 Production Command Engine.
 * Enforces the fixed pipeline:
 * REQUEST -> SCHEMA_VALIDATION -> TARGET_VALIDATION -> PERMISSION_CHECK -> EXECUTION -> STATE_VERIFICATION -> RESPONSE
 */
export class CommandEngine extends EventEmitter {
  private readonly supervisor: ObsConnectionSupervisor;
  readonly registry: CommandRegistry;
  readonly validator: ContractValidator;
  readonly logger: BoundedExecutionLogger;
  readonly permissionPolicy: PermissionPolicyEvaluator;
  private readonly defaultTimeoutMs: number;
  private readonly now: () => number;

  constructor(opts: CommandEngineOptions) {
    super();
    this.supervisor = opts.supervisor;
    this.registry = opts.registry ?? new CommandRegistry();
    this.validator = opts.validator ?? new ContractValidator();
    this.logger = opts.logger ?? new BoundedExecutionLogger();
    this.permissionPolicy = opts.permissionPolicy ?? new PermissionPolicyEvaluator();
    this.defaultTimeoutMs = opts.defaultTimeoutMs ?? REQUEST_TIMEOUT_MS;
    this.now = opts.clock ?? (() => Date.now());
  }

  setPermissionPolicy(policy: PermissionPolicy): void {
    this.permissionPolicy.setPolicy(policy);
  }

  async execute<TReq extends object = Record<string, unknown>, TRes = unknown>(
    command: string,
    payload: TReq,
    options?: ExecuteCommandOptions,
  ): Promise<CommandResult<TRes>> {
    const startedAtMs = this.now();
    const commandId = `cmd_${randomHex(8)}`;
    const correlationId = options?.correlationId ?? `m${randomHex(8)}`;
    let currentStage: CommandExecutionStage = 'REQUEST';

    const buildFailure = (
      status: CommandExecutionStatus,
      failedStage: CommandExecutionStage,
      code: string,
      message: string,
      retryable: boolean,
    ): CommandResult<TRes> => {
      const completedAtMs = this.now();
      const durationMs = Math.max(0, completedAtMs - startedAtMs);
      const record: CommandExecutionRecord = {
        commandId,
        correlationId,
        commandName: command,
        target: extractTarget(payload),
        parameters: { ...payload } as Record<string, unknown>,
        timestampMs: startedAtMs,
        stage: failedStage,
        status,
        durationMs,
        verified: false,
        error: { code, message, retryable },
      };
      this.logger.record(record);
      this.emit('commandRecorded', record);
      return {
        ok: false,
        commandId,
        correlationId,
        command,
        status,
        stage: failedStage,
        durationMs,
        error: { code, message, retryable },
        record,
      };
    };

    if (options?.signal?.aborted) {
      return buildFailure(
        'CANCELLED',
        'REQUEST',
        'EXECUTION_CANCELLED',
        'Command cancelled before execution',
        false,
      );
    }

    // Stage 2: SCHEMA_VALIDATION
    currentStage = 'SCHEMA_VALIDATION';
    if (!isAllowlistedCommand(command)) {
      return buildFailure(
        'FAILED',
        currentStage,
        'COMMAND_NOT_ALLOWED',
        `Command is not allowlisted: ${command}`,
        false,
      );
    }
    const reqSchema = COMMAND_SCHEMAS[command].request;
    const reqValidation = this.validator.validate(reqSchema, payload);
    if (!reqValidation.valid) {
      return buildFailure(
        'FAILED',
        currentStage,
        'INVALID_SCHEMA',
        reqValidation.errors.join('; '),
        false,
      );
    }

    const definition = this.registry.get<TReq, TRes>(command);
    if (!definition) {
      return buildFailure(
        'FAILED',
        currentStage,
        'UNSUPPORTED_OPERATION',
        `No handler registered for command: ${command}`,
        false,
      );
    }

    const timeoutMs = options?.timeoutMs ?? definition.defaultTimeoutMs ?? this.defaultTimeoutMs;
    const ac = new AbortController();
    let timedOut = false;
    let userAborted = false;

    const onParentAbort = () => {
      userAborted = true;
      ac.abort(new IpcClientError('EXECUTION_CANCELLED', 'Command execution cancelled', false));
    };
    if (options?.signal) {
      options.signal.addEventListener('abort', onParentAbort, { once: true });
    }
    const timeoutTimer = setTimeout(() => {
      timedOut = true;
      ac.abort(
        new IpcClientError(
          'REQUEST_TIMEOUT',
          `Command ${command} timed out after ${timeoutMs} ms`,
          true,
        ),
      );
    }, timeoutMs);

    const ctx: CommandHandlerContext = {
      commandId,
      correlationId,
      supervisor: this.supervisor,
      signal: ac.signal,
      timeoutMs,
    };

    try {
      // Stage 3: TARGET_VALIDATION
      currentStage = 'TARGET_VALIDATION';
      if (this.supervisor.getStatusSnapshot().state !== 'AUTHENTICATED') {
        throw new IpcClientError(
          'OBS_NOT_CONNECTED',
          `OBS native endpoint is not connected (state=${this.supervisor.getStatusSnapshot().state})`,
          true,
        );
      }
      if (definition.validateTarget) {
        await definition.validateTarget(payload, ctx);
      }
      if (ac.signal.aborted) {
        throw ac.signal.reason;
      }

      // Stage 4: PERMISSION_CHECK
      currentStage = 'PERMISSION_CHECK';
      const perm = this.permissionPolicy.evaluate(command, definition.tier);
      if (!perm.allowed) {
        throw new IpcClientError(
          'PERMISSION_DENIED',
          perm.reason ?? `Permission denied for ${command}`,
          false,
        );
      }

      // Stage 5: EXECUTION
      currentStage = 'EXECUTION';
      const result = (await definition.execute(payload, ctx)) as TRes;
      if (ac.signal.aborted) {
        throw ac.signal.reason;
      }

      // Stage 6: STATE_VERIFICATION
      currentStage = 'STATE_VERIFICATION';
      const resSchema = COMMAND_SCHEMAS[command].response;
      const resValidation = this.validator.validate(resSchema, result);
      if (!resValidation.valid) {
        throw new IpcClientError(
          'STATE_VERIFICATION_FAILED',
          `Response schema check failed: ${resValidation.errors.join('; ')}`,
          false,
        );
      }
      if (definition.verifyState) {
        const verified = await definition.verifyState(payload, result, ctx);
        if (verified !== true) {
          const msg =
            typeof verified === 'string'
              ? verified
              : `Post-execution state verification failed for ${command}`;
          throw new IpcClientError('STATE_VERIFICATION_FAILED', msg, false);
        }
      }

      // Stage 7: RESPONSE
      const completedAtMs = this.now();
      const durationMs = Math.max(0, completedAtMs - startedAtMs);
      const record: CommandExecutionRecord = {
        commandId,
        correlationId,
        commandName: command,
        target: extractTarget(payload),
        parameters: { ...payload } as Record<string, unknown>,
        timestampMs: startedAtMs,
        stage: 'RESPONSE',
        status: 'SUCCEEDED',
        durationMs,
        verified: true,
        ...(typeof result === 'object' && result !== null
          ? { result: result as Record<string, unknown> }
          : {}),
      };
      this.logger.record(record);
      this.emit('commandRecorded', record);
      return {
        ok: true,
        commandId,
        correlationId,
        command,
        status: 'SUCCEEDED',
        stage: 'RESPONSE',
        durationMs,
        data: result,
        record,
      };
    } catch (err) {
      const code = timedOut
        ? 'REQUEST_TIMEOUT'
        : userAborted
          ? 'EXECUTION_CANCELLED'
          : err instanceof IpcClientError
            ? err.code
            : 'INTERNAL_ERROR';
      const status: CommandExecutionStatus =
        userAborted || code === 'EXECUTION_CANCELLED' ? 'CANCELLED' : 'FAILED';
      const message = err instanceof Error ? err.message : String(err);
      const retryable = err instanceof IpcClientError ? err.retryable : false;
      return buildFailure(status, currentStage, code, message, retryable);
    } finally {
      clearTimeout(timeoutTimer);
      if (options?.signal) {
        options.signal.removeEventListener('abort', onParentAbort);
      }
    }
  }

  async executeOrThrow<TReq extends object = Record<string, unknown>, TRes = unknown>(
    command: string,
    payload: TReq,
    options?: ExecuteCommandOptions,
  ): Promise<TRes> {
    const res = await this.execute<TReq, TRes>(command, payload, options);
    if (!res.ok) {
      const err = res.error ?? {
        code: 'INTERNAL_ERROR',
        message: 'Unknown command error',
        retryable: false,
      };
      throw new CommandEngineError(err.code, err.message, err.retryable, res.record);
    }
    return res.data as TRes;
  }
}

function extractTarget(payload: object): string | null {
  const rec = payload as Record<string, unknown>;
  for (const key of ['sceneName', 'sceneUuid', 'sourceName', 'sourceUuid', 'sceneItemId']) {
    const val = rec[key];
    if (typeof val === 'string' || typeof val === 'number') {
      return String(val);
    }
  }
  return null;
}
