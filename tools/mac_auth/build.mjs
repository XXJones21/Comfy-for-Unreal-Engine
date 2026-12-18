// From this directory: npm ci --ignore-scripts && node build.mjs
import { build } from 'esbuild';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
const here = dirname(fileURLToPath(import.meta.url));
await build({
  absWorkingDir: here, entryPoints: ['finish.js'], bundle: true, platform: 'browser',
  target: 'safari16', format: 'iife', globalName: 'ComfyFirebase', minify: true,
  legalComments: 'eof', outfile: resolve(here, '../../Resources/Bridge/firebase_signin.js'),
  banner: { js: '// Generated from tools/mac_auth/finish.js. See firebase_licenses.txt.' }
});
