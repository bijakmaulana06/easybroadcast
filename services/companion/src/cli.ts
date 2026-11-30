import { ContractValidator } from '@easybroadcast/contracts';
import {
  ObsConnectionSupervisor,
  WindowsNamedPipeTransport,
  createProductionRuntime,
  defaultTokenPath,
} from './index.js';

function printUsage(): void {
  console.error(
    [
      'EasyBroadcast Phase 1 Production Command CLI',
      '',
      'Usage:',
      '  npm run ctl -- context',
      '  npm run ctl -- <command> [jsonPayload]',
      '',
      'Examples:',
      '  npm run ctl -- obs.getPluginStatus',
      '  npm run ctl -- scene.list',
      '  npm run ctl -- scene.switch "{\\"sceneName\\":\\"Scene\\"}"',
      '  npm run ctl -- audio.setMute "{\\"sourceName\\":\\"Mic/Aux\\",\\"muted\\":true}"',
      '  npm run ctl -- output.startRecording',
      '  npm run ctl -- device.list',
      '  npm run ctl -- system.getTelemetry',
    ].join('\n'),
  );
}

async function main(): Promise<void> {
  const args = process.argv.slice(2);
  const cmd = args[0];
  if (!cmd || cmd === '--help' || cmd === '-h') {
    printUsage();
    process.exit(cmd ? 0 : 1);
  }

  let payload: Record<string, unknown> = {};
  if (args[1]) {
    try {
      const parsed: unknown = JSON.parse(args[1]);
      if (typeof parsed !== 'object' || parsed === null || Array.isArray(parsed)) {
        throw new Error('JSON payload must be an object');
      }
      payload = parsed as Record<string, unknown>;
    } catch (err) {
      console.error(`Invalid JSON payload: ${err instanceof Error ? err.message : String(err)}`);
      process.exit(1);
    }
  }

  const validator = new ContractValidator();
  const supervisor = new ObsConnectionSupervisor({
    transport: new WindowsNamedPipeTransport(),
    tokenPath: defaultTokenPath(),
    validator,
    baseBackoffMs: 150,
    maxBackoffMs: 500,
    heartbeatIntervalMs: 0,
  });
  const runtime = createProductionRuntime(supervisor, { pollIntervalMs: 0 });

  const deadline = Date.now() + 5_000;
  supervisor.start();
  try {
    while (supervisor.getStatusSnapshot().state !== 'AUTHENTICATED') {
      if (Date.now() >= deadline) {
        const snap = supervisor.getStatusSnapshot();
        console.error(
          JSON.stringify(
            {
              ok: false,
              error: {
                code: 'OBS_NOT_CONNECTED',
                message: `Timed out connecting to OBS (${snap.connectionState}: ${snap.reason ?? 'unknown'})`,
              },
            },
            null,
            2,
          ),
        );
        process.exit(1);
      }
      await new Promise((r) => setTimeout(r, 50));
    }

    if (cmd === 'context') {
      const ctx = await runtime.context.refreshAll();
      console.log(JSON.stringify({ ok: true, context: ctx }, null, 2));
      process.exit(0);
    }

    const result = await runtime.engine.execute(cmd, payload);
    console.log(JSON.stringify(result, null, 2));
    process.exit(result.ok ? 0 : 1);
  } finally {
    runtime.context.stop();
    supervisor.stop();
  }
}

void main();
