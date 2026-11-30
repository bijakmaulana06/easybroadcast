import type { AllowlistedCommand } from '@easybroadcast/contracts';

export type CommandPermissionTier = 'READ_ONLY' | 'PRODUCTION_CONTROL' | 'SYSTEM_MUTATION';

export interface PermissionPolicy {
  allowedTiers?: ReadonlySet<CommandPermissionTier>;
  deniedCommands?: ReadonlySet<string>;
  allowedCommands?: ReadonlySet<string>;
}

export interface PermissionDecision {
  allowed: boolean;
  reason?: string;
}

export const COMMAND_TIERS: Record<AllowlistedCommand, CommandPermissionTier> = {
  'system.ping': 'READ_ONLY',
  'system.getStatus': 'READ_ONLY',
  'obs.getPluginStatus': 'READ_ONLY',
  'scene.list': 'READ_ONLY',
  'scene.getActive': 'READ_ONLY',
  'scene.switch': 'PRODUCTION_CONTROL',
  'source.list': 'READ_ONLY',
  'source.getInfo': 'READ_ONLY',
  'source.listForScene': 'READ_ONLY',
  'source.getVisibility': 'READ_ONLY',
  'source.setVisibility': 'PRODUCTION_CONTROL',
  'audio.listSources': 'READ_ONLY',
  'audio.getSource': 'READ_ONLY',
  'audio.setVolume': 'PRODUCTION_CONTROL',
  'audio.setMute': 'PRODUCTION_CONTROL',
  'audio.listDevices': 'READ_ONLY',
  'output.getStatus': 'READ_ONLY',
  'output.startStreaming': 'SYSTEM_MUTATION',
  'output.stopStreaming': 'SYSTEM_MUTATION',
  'output.startRecording': 'PRODUCTION_CONTROL',
  'output.stopRecording': 'PRODUCTION_CONTROL',
  'output.startVirtualCam': 'PRODUCTION_CONTROL',
  'output.stopVirtualCam': 'PRODUCTION_CONTROL',
  'device.list': 'READ_ONLY',
  'system.getTelemetry': 'READ_ONLY',
};

export class PermissionPolicyEvaluator {
  private policy: PermissionPolicy;

  constructor(policy: PermissionPolicy = {}) {
    this.policy = policy;
  }

  setPolicy(policy: PermissionPolicy): void {
    this.policy = policy;
  }

  getPolicy(): PermissionPolicy {
    return this.policy;
  }

  evaluate(command: AllowlistedCommand, tier: CommandPermissionTier): PermissionDecision {
    if (this.policy.deniedCommands?.has(command)) {
      return { allowed: false, reason: `Command ${command} is explicitly denied by policy` };
    }
    if (this.policy.allowedCommands && !this.policy.allowedCommands.has(command)) {
      return { allowed: false, reason: `Command ${command} is not in allowedCommands policy` };
    }
    if (this.policy.allowedTiers && !this.policy.allowedTiers.has(tier)) {
      return { allowed: false, reason: `Permission tier ${tier} is not permitted by policy` };
    }
    return { allowed: true };
  }
}
