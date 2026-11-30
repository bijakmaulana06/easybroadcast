import type { CommandExecutionRecord } from '@easybroadcast/contracts';

export class BoundedExecutionLogger {
  private readonly maxEntries: number;
  private readonly entries: CommandExecutionRecord[] = [];

  constructor(maxEntries = 500) {
    if (maxEntries < 1) {
      throw new Error('maxEntries must be >= 1');
    }
    this.maxEntries = maxEntries;
  }

  record(entry: CommandExecutionRecord): void {
    this.entries.push(entry);
    if (this.entries.length > this.maxEntries) {
      this.entries.splice(0, this.entries.length - this.maxEntries);
    }
  }

  list(limit?: number): CommandExecutionRecord[] {
    if (limit === undefined || limit >= this.entries.length) {
      return [...this.entries];
    }
    if (limit <= 0) {
      return [];
    }
    return this.entries.slice(this.entries.length - limit);
  }

  getById(commandId: string): CommandExecutionRecord | undefined {
    return this.entries.find((e) => e.commandId === commandId);
  }

  get size(): number {
    return this.entries.length;
  }

  clear(): void {
    this.entries.length = 0;
  }
}
