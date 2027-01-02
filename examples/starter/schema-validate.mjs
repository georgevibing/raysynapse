// SPDX-License-Identifier: MIT
// Lightweight draft 2020-12 JSON Schema validator used by tests to check game.schema.json
// and cli-output.schema.json with zero external dependencies.

function typeOf(value) {
  if (value === null) return 'null';
  if (Array.isArray(value)) return 'array';
  return typeof value;
}

function matchesType(value, expected) {
  if (Array.isArray(expected)) return expected.some((t) => matchesType(value, t));
  if (expected === 'integer') return typeof value === 'number' && Number.isInteger(value);
  if (expected === 'number') return typeof value === 'number' && Number.isFinite(value);
  return typeOf(value) === expected;
}

function resolveRef(root, ref) {
  if (!ref.startsWith('#/')) throw Error(`Unsupported $ref: ${ref}`);
  let node = root;
  for (const part of ref.slice(2).split('/')) {
    const key = part.replaceAll('~1', '/').replaceAll('~0', '~');
    if (node == null || !Object.hasOwn(node, key)) throw Error(`Broken $ref: ${ref}`);
    node = node[key];
  }
  return node;
}

export function validateSchema(value, schema, root = schema, path = '$') {
  const errors = [];
  if (schema === true) return errors;
  if (schema === false) return [`${path}: disallowed`];

  if (schema.$ref) {
    const target = resolveRef(root, schema.$ref);
    errors.push(...validateSchema(value, target, root, path));
    return errors;
  }

  if (schema.oneOf) {
    const passed = schema.oneOf.filter((sub) => validateSchema(value, sub, root, path).length === 0);
    if (passed.length !== 1) errors.push(`${path}: expected exactly one oneOf branch to match (matched ${passed.length})`);
  }
  if (schema.anyOf) {
    const passed = schema.anyOf.some((sub) => validateSchema(value, sub, root, path).length === 0);
    if (!passed) errors.push(`${path}: did not match any anyOf branch`);
  }
  if (schema.allOf) {
    for (const sub of schema.allOf) errors.push(...validateSchema(value, sub, root, path));
  }
  if (Object.hasOwn(schema, 'const') && value !== schema.const) {
    errors.push(`${path}: expected const ${JSON.stringify(schema.const)}, got ${JSON.stringify(value)}`);
  }
  if (schema.enum && !schema.enum.includes(value)) {
    errors.push(`${path}: expected one of ${JSON.stringify(schema.enum)}, got ${JSON.stringify(value)}`);
  }
  if (schema.type !== undefined && !matchesType(value, schema.type)) {
    errors.push(`${path}: expected type ${JSON.stringify(schema.type)}, got ${typeOf(value)}`);
    return errors;
  }

  if (typeof value === 'number') {
    if (schema.minimum !== undefined && value < schema.minimum) errors.push(`${path}: ${value} < minimum ${schema.minimum}`);
    if (schema.maximum !== undefined && value > schema.maximum) errors.push(`${path}: ${value} > maximum ${schema.maximum}`);
    if (schema.exclusiveMinimum !== undefined && value <= schema.exclusiveMinimum) errors.push(`${path}: ${value} <= exclusiveMinimum ${schema.exclusiveMinimum}`);
    if (schema.exclusiveMaximum !== undefined && value >= schema.exclusiveMaximum) errors.push(`${path}: ${value} >= exclusiveMaximum ${schema.exclusiveMaximum}`);
  }

  if (typeof value === 'string') {
    if (schema.minLength !== undefined && value.length < schema.minLength) errors.push(`${path}: length ${value.length} < minLength ${schema.minLength}`);
    if (schema.maxLength !== undefined && value.length > schema.maxLength) errors.push(`${path}: length ${value.length} > maxLength ${schema.maxLength}`);
    if (schema.pattern !== undefined && !new RegExp(schema.pattern).test(value)) errors.push(`${path}: ${JSON.stringify(value)} does not match /${schema.pattern}/`);
  }

  if (Array.isArray(value)) {
    if (schema.minItems !== undefined && value.length < schema.minItems) errors.push(`${path}: length ${value.length} < minItems ${schema.minItems}`);
    if (schema.maxItems !== undefined && value.length > schema.maxItems) errors.push(`${path}: length ${value.length} > maxItems ${schema.maxItems}`);
    let start = 0;
    if (Array.isArray(schema.prefixItems)) {
      for (let i = 0; i < Math.min(value.length, schema.prefixItems.length); ++i) {
        errors.push(...validateSchema(value[i], schema.prefixItems[i], root, `${path}[${i}]`));
      }
      start = schema.prefixItems.length;
    }
    if (schema.items !== undefined) {
      for (let i = start; i < value.length; ++i) {
        errors.push(...validateSchema(value[i], schema.items, root, `${path}[${i}]`));
      }
    }
  }

  if (value && typeof value === 'object' && !Array.isArray(value)) {
    if (Array.isArray(schema.required)) {
      for (const req of schema.required) {
        if (!Object.hasOwn(value, req)) errors.push(`${path}: missing required property "${req}"`);
      }
    }
    const props = schema.properties ?? {};
    const patterns = Object.entries(schema.patternProperties ?? {}).map(([pat, sub]) => [new RegExp(pat), sub]);
    for (const [k, v] of Object.entries(value)) {
      let matched = false;
      if (Object.hasOwn(props, k)) {
        matched = true;
        errors.push(...validateSchema(v, props[k], root, `${path}.${k}`));
      }
      for (const [re, sub] of patterns) {
        if (re.test(k)) {
          matched = true;
          errors.push(...validateSchema(v, sub, root, `${path}.${k}`));
        }
      }
      if (!matched && schema.additionalProperties !== undefined) {
        if (schema.additionalProperties === false) errors.push(`${path}: unexpected property "${k}"`);
        else errors.push(...validateSchema(v, schema.additionalProperties, root, `${path}.${k}`));
      }
    }
  }
  return errors;
}

// The state example shares the guide with command responses and input scripts.
export function stateExample(markdown) {
  const examples = [...markdown.matchAll(/```json\r?\n([\s\S]*?)```/g)].map((block) => JSON.parse(block[1]));
  const state = examples.find((example) => example && typeof example === 'object' && 'frame' in example);
  if (!state) throw new Error('docs/agent-json.md must show a state file');
  return state;
}

// Recursive key-equality check across every nested object of a state snapshot.
// Returns mismatch descriptions (empty array means exact match). Skips the contents of
// top-level `game` (caller-defined fields), while still requiring the top-level `game` key.
export function diffStateKeys(expected, actual, path = '$') {
  const isObj = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
  const diffs = [];
  if (isObj(expected) && isObj(actual)) {
    const expKeys = Object.keys(expected).sort();
    const actKeys = Object.keys(actual).sort();
    if (expKeys.length !== actKeys.length || expKeys.some((k, i) => k !== actKeys[i])) {
      diffs.push(`${path}: expected keys [${expKeys.join(', ')}], got [${actKeys.join(', ')}]`);
      return diffs;
    }
    for (const k of expKeys) {
      if (path === '$' && k === 'game') continue;
      diffs.push(...diffStateKeys(expected[k], actual[k], `${path}.${k}`));
    }
    return diffs;
  }
  if (Array.isArray(expected) && Array.isArray(actual) && expected.length && actual.length && isObj(expected[0]) && isObj(actual[0])) {
    diffs.push(...diffStateKeys(expected[0], actual[0], `${path}[0]`));
  }
  return diffs;
}
