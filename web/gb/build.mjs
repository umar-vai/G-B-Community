// Production build with the project's own Telegram API credentials.
//
//   node gb/build.mjs [key file]
//
// TELEGRAM_API_ID and TELEGRAM_API_HASH from the environment win (CI). Otherwise
// they are read from the key file, by default ../../.keys/telegram-api.txt next
// to the repository. Nothing is written to disk and nothing is printed, but the
// built JavaScript does contain both values.
import { spawnSync } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const webDir = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const keyFile = resolve(process.argv[2] || resolve(webDir, '../../.keys/telegram-api.txt'));
const env = { ...process.env, APP_ENV: 'production' };

if (!env.TELEGRAM_API_ID || !env.TELEGRAM_API_HASH) {
  if (!existsSync(keyFile)) {
    fail(`Set TELEGRAM_API_ID and TELEGRAM_API_HASH, or create ${keyFile}`);
  }
  const text = readFileSync(keyFile, 'utf8');
  env.TELEGRAM_API_ID = readValue(text, 'API_ID', '\\d+');
  env.TELEGRAM_API_HASH = readValue(text, 'API_HASH', '[0-9a-f]{32}');
}

const result = spawnSync(process.execPath, [resolve(webDir, 'node_modules/vite/bin/vite.js'), 'build'], {
  cwd: webDir,
  env,
  stdio: 'inherit',
});
process.exit(result.status ?? 1);

// Accepts both TELEGRAM_API_ID=… and the desktop build's TDESKTOP_API_ID=…
function readValue(text, name, pattern) {
  const match = text.match(new RegExp(`^(?:TELEGRAM|TDESKTOP)_${name}=(${pattern})\\s*$`, 'm'));
  if (!match) fail(`No valid ${name} line in ${keyFile}`);
  return match[1];
}

function fail(message) {
  console.error(message);
  process.exit(1);
}
