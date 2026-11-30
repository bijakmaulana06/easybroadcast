export * from './ipc/transport/interface.js';
export * from './ipc/transport/namedPipeClient.js';
export * from './ipc/transport/unixSocketClient.js';
export * from './security/tokenReader.js';
export * from './ipc/obsIpcClient.js';
export * from './runtime/connectionSupervisor.js';
export * from './engine/permissionPolicy.js';
export * from './engine/executionLogger.js';
export * from './engine/commandRegistry.js';
export * from './engine/commandEngine.js';
export * from './controllers/sceneController.js';
export * from './controllers/sourceController.js';
export * from './controllers/audioController.js';
export * from './controllers/outputController.js';
export * from './controllers/deviceController.js';
export * from './context/systemContextMonitor.js';

import { AudioController } from './controllers/audioController.js';
import { DeviceController } from './controllers/deviceController.js';
import { OutputController } from './controllers/outputController.js';
import { SceneController } from './controllers/sceneController.js';
import { SourceController } from './controllers/sourceController.js';
import { SystemContextMonitor, registerSystemCommands } from './context/systemContextMonitor.js';
import { CommandEngine, type CommandEngineOptions } from './engine/commandEngine.js';
import type { ObsConnectionSupervisor } from './runtime/connectionSupervisor.js';

export interface ProductionRuntime {
  supervisor: ObsConnectionSupervisor;
  engine: CommandEngine;
  scenes: SceneController;
  sources: SourceController;
  audio: AudioController;
  outputs: OutputController;
  devices: DeviceController;
  context: SystemContextMonitor;
}

export interface CreateProductionRuntimeOptions {
  engineOptions?: Omit<CommandEngineOptions, 'supervisor'>;
  pollIntervalMs?: number;
  staleTtlMs?: number;
}

export function createProductionRuntime(
  supervisor: ObsConnectionSupervisor,
  opts: CreateProductionRuntimeOptions = {},
): ProductionRuntime {
  const engine = new CommandEngine({
    supervisor,
    ...opts.engineOptions,
  });
  registerSystemCommands(engine);
  const scenes = new SceneController(engine);
  const sources = new SourceController(engine);
  const audio = new AudioController(engine);
  const outputs = new OutputController(engine);
  const devices = new DeviceController(engine);
  const context = new SystemContextMonitor({
    supervisor,
    engine,
    ...(opts.pollIntervalMs !== undefined ? { pollIntervalMs: opts.pollIntervalMs } : {}),
    ...(opts.staleTtlMs !== undefined ? { staleTtlMs: opts.staleTtlMs } : {}),
  });

  return {
    supervisor,
    engine,
    scenes,
    sources,
    audio,
    outputs,
    devices,
    context,
  };
}
