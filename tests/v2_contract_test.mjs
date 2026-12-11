import {readFile} from 'node:fs/promises';
import {fileURLToPath} from 'node:url';
import path from 'node:path';
import assert from 'node:assert/strict';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const [codec, contract, pins, settings, rulesText] = await Promise.all([
  readFile(path.join(root, 'HidroponikESP32_V2/json_codec.h'), 'utf8'),
  readFile(path.join(root, 'docs/CONTRACT.md'), 'utf8'),
  readFile(path.join(root, 'HidroponikESP32_V2/pins.h'), 'utf8'),
  readFile(path.join(root, 'HidroponikESP32_V2/setting.h'), 'utf8'),
  readFile(path.join(root, 'firebase.rules.json'), 'utf8')
]);
const rules = JSON.parse(rulesText).rules;
const keys = text => [...text.matchAll(/doc\["([^"]+)"\]/g)].map(m => m[1]);
const common = codec.split('void common(')[1].split('bool telemetry(')[0];
const telemetry = codec.split('bool telemetry(')[1].split('bool history(')[0];
const history = codec.split('bool history(')[1];
const pumpKeys = Array.from({length: 4}, (_, i) => [`pump_k_${i + 1}`, `pump_ml10_${i + 1}`]).flat();
const actualTelemetry = new Set([...keys(common), ...keys(telemetry), ...pumpKeys]);
const actualHistory = new Set([...keys(common), ...keys(history)]);
const fieldKeys = obj => new Set(Object.keys(obj).filter(k => !k.startsWith('.') && !k.startsWith('$')));
assert.deepEqual(actualTelemetry, fieldKeys(rules.hidroponik.telemetry), 'V2 telemetry/rules keys drifted');
assert.deepEqual(actualHistory, fieldKeys(rules.hidroponik.history.$pushId), 'V2 history/rules keys drifted');
const examples = [...contract.matchAll(/```json\s*([\s\S]*?)```/g)].map(m => JSON.parse(m[1]));
assert.deepEqual(new Set(Object.keys(examples[0])), actualTelemetry, 'V2 documented telemetry differs');
assert.deepEqual(new Set(Object.keys(examples[2])), actualHistory, 'V2 documented history differs');
const physical = [...pins.matchAll(/\/\/\s+(\d+)\s+\|/g)].map(m => Number(m[1]));
assert.deepEqual(physical, Array.from({length: 38}, (_, i) => i + 1));
const relays = settings.match(/RELAYS\[8\]\s*=\s*\{([^}]+)\}/)[1].split(',').map(Number);
assert.deepEqual(relays, [16, 17, 18, 19, 25, 26, 27, 13]);
console.log(`V2 contract checks passed: ${actualTelemetry.size} telemetry fields, ${actualHistory.size} history fields, 38 physical pins.`);
