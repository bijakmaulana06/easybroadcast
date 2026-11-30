import { Ajv2020 } from 'ajv/dist/2020.js';
import { readdirSync, readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

export function schemasDir(): string {
  return join(dirname(fileURLToPath(import.meta.url)), '..', 'schemas');
}

export function fixturesDir(): string {
  return join(dirname(fileURLToPath(import.meta.url)), '..', 'fixtures');
}

export interface ValidationResult {
  valid: boolean;
  errors: string[];
}

/** Draft 2020-12 validator over every schema in packages/contracts/schemas. */
export class ContractValidator {
  private readonly ajv: Ajv2020;

  constructor(dir: string = schemasDir()) {
    this.ajv = new Ajv2020({ strict: true, allErrors: true, allowUnionTypes: false });
    for (const file of readdirSync(dir).filter((f) => f.endsWith('.schema.json'))) {
      const schema = JSON.parse(readFileSync(join(dir, file), 'utf8')) as object;
      this.ajv.addSchema(schema, file.replace(/\.schema\.json$/, ''));
    }
  }

  has(name: string): boolean {
    return this.ajv.getSchema(name) !== undefined;
  }

  validate(name: string, data: unknown): ValidationResult {
    const fn = this.ajv.getSchema(name);
    if (!fn) {
      return { valid: false, errors: [`unknown schema: ${name}`] };
    }
    const valid = fn(data) as boolean;
    const errors = (fn.errors ?? []).map((e) =>
      `${e.instancePath || '/'} ${e.message ?? ''}`.trim(),
    );
    return { valid, errors };
  }
}
