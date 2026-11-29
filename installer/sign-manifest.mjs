// Signs a GB update manifest with the Ed25519 private key.
// Usage: node sign-manifest.mjs <payload.json> <private-key.pem> <out.json>
// Output: {"payload":"<base64 of payload bytes>","signature":"<base64>"}
// The app (gb/updates/gb_updates.cpp) verifies it with the public key
// compiled into it.
import { createPrivateKey, sign } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';

const [payloadPath, keyPath, outPath] = process.argv.slice(2);
if (!payloadPath || !keyPath || !outPath) {
  console.error('usage: node sign-manifest.mjs <payload.json> <key.pem> <out.json>');
  process.exit(2);
}
const payload = readFileSync(payloadPath);
JSON.parse(payload.toString('utf8')); // must be valid JSON
const key = createPrivateKey(readFileSync(keyPath));
const signature = sign(null, payload, key);
writeFileSync(outPath, JSON.stringify({
  payload: payload.toString('base64'),
  signature: signature.toString('base64'),
}));
console.log('signed', outPath);
