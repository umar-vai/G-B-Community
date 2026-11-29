// Puts together what the website Worker serves, in dist/.
//
//   node assemble.mjs        public/ only ("/" says the web app is not here yet)
//   node assemble.mjs --web  the built web app (../web/dist) at "/", plus public/
//
// GB_WEB_LIVE=true in the environment means the same as --web.
import { cpSync, existsSync, readdirSync, rmSync, statSync } from 'node:fs';
import { dirname, join, relative, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const MAX_FILES = 20000; // Workers static assets limits
const MAX_FILE_BYTES = 25 * 1024 * 1024;

const siteDir = dirname(fileURLToPath(import.meta.url));
const publicDir = resolve(siteDir, 'public');
const webDir = resolve(siteDir, '../web/dist');
const outDir = resolve(siteDir, 'dist');
const withWeb = process.argv.includes('--web') || process.env.GB_WEB_LIVE === 'true';

rmSync(outDir, { recursive: true, force: true });
cpSync(publicDir, outDir, { recursive: true });

if (withWeb) {
  if (!existsSync(join(webDir, 'index.html'))) {
    fail('web/dist is missing: build the web app first (cd web; node gb/build.mjs)');
  }
  // The app takes over the home page. Any other shared path would be a mistake
  const clashes = listFiles(webDir).filter((file) => file !== 'index.html'
    && (existsSync(join(publicDir, file)) || /^download(\.html$|\/)/.test(file)));
  if (clashes.length) fail(`The web app and the website both have: ${clashes.join(', ')}`);
  cpSync(webDir, outDir, { recursive: true });
}

const files = listFiles(outDir);
if (files.length > MAX_FILES) fail(`${files.length} files, over the limit of ${MAX_FILES}`);
const large = files.filter((file) => statSync(join(outDir, file)).size > MAX_FILE_BYTES);
if (large.length) fail(`Over 25 MiB: ${large.join(', ')}`);

console.log(`dist/: ${files.length} files, home page: ${withWeb ? 'web app' : 'placeholder'}`);

function listFiles(root) {
  return readdirSync(root, { recursive: true, withFileTypes: true })
    .filter((entry) => entry.isFile())
    .map((entry) => relative(root, join(entry.parentPath, entry.name)).replaceAll('\\', '/'));
}

function fail(message) {
  console.error(message);
  process.exit(1);
}
