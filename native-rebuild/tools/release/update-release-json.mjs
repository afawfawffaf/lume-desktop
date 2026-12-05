#!/usr/bin/env node
// Generates and verifies docs/release.json from local release artifacts.
//
//   node tools/release/update-release-json.mjs --artifacts <dir> [--check]
//
// Reads the installer and complete-portable ZIP produced by the packaging
// scripts plus their sidecars (LumeSetup-*.exe.sha256.txt, *.zip.sha256),
// then writes ../docs/release.json with tag, sizes and SHA-256 digests.
// --check re-derives everything and fails when the committed release.json
// disagrees with the artifacts, so a hand-edited or stale download page
// cannot ship silently.

import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';

const args = process.argv.slice(2);
const flag = name => {
  const i = args.indexOf(name);
  if (i < 0 || i + 1 >= args.length) return undefined;
  return args[i + 1];
};
const checkOnly = args.includes('--check');
const artifacts = flag('--artifacts');
if (!artifacts) {
  console.error('usage: node tools/release/update-release-json.mjs --artifacts <dir> [--check]');
  process.exit(2);
}
const root = process.cwd(); // native-rebuild/
const repo = path.dirname(root); // E:/ceshi/source
const docsRelease = path.join(repo, 'docs', 'release.json');
const sha256 = file => crypto.createHash('sha256').update(fs.readFileSync(file)).digest('hex');

const version = fs.readFileSync(path.join(root, 'CMakeLists.txt'), 'utf8')
  .match(/project\(LumeNativeRebuild VERSION ([\d.]+)/)?.[1];
if (!version) { console.error('cannot read product version from CMakeLists.txt'); process.exit(2); }

const dir = fs.readdirSync(artifacts);
const installerName = `LumeSetup-${version}.exe`;
const zipName = dir.find(n => /^Lume-Complete-x64-[\d.]+-[0-9a-f]+\.zip$/.test(n));
const installer = path.join(artifacts, installerName);
const zip = zipName ? path.join(artifacts, zipName) : undefined;
for (const [label, file] of [['installer', installer], ['portable zip', zip]]) {
  if (!file || !fs.existsSync(file)) { console.error(`missing ${label} in ${artifacts}`); process.exit(2); }
}

// Preferred digest sources are the packaging sidecars; fall back to hashing.
const readInstallerSidecar = () => {
  for (const name of dir) {
    if (!name.startsWith(installerName) || !name.endsWith('.sha256.txt')) continue;
    const text = fs.readFileSync(path.join(artifacts, name), 'utf8');
    const hash = text.match(/^sha256=([0-9A-Fa-f]{64})$/m)?.[1];
    const bytes = text.match(/^bytes=(\d+)$/m)?.[1];
    if (hash) return { hash: hash.toLowerCase(), bytes: bytes ? Number(bytes) : fs.statSync(installer).size };
  }
  return undefined;
};
const installerSidecar = readInstallerSidecar();
const installerHash = installerSidecar?.hash ?? sha256(installer);
const installerSize = installerSidecar?.bytes ?? fs.statSync(installer).size;
const zipHash = sha256(zip);
const zipSize = fs.statSync(zip).size;

const origin = 'https://github.com/afawfawffaf/lume-desktop';
const next = {
  tag: `v${version}`,
  name: `Lume ${version} Windows x64`,
  releaseUrl: `${origin}/releases/tag/v${version}`,
  runtime: 'mpv',
  asset: {
    name: installerName,
    size: installerSize,
    downloadUrl: `${origin}/releases/download/v${version}/${installerName}`,
    sha256: installerHash,
  },
  portable: {
    name: zipName,
    size: zipSize,
    downloadUrl: `${origin}/releases/download/v${version}/${zipName}`,
    sha256: zipHash,
  },
};

const existing = fs.existsSync(docsRelease)
  ? JSON.parse(fs.readFileSync(docsRelease, 'utf8'))
  : undefined;
const same = JSON.stringify(existing) === JSON.stringify(next);

if (checkOnly) {
  if (!same) {
    console.error(`docs/release.json does not match the artifacts in ${artifacts}`);
    console.error('expected: ' + JSON.stringify(next, null, 2));
    console.error('committed: ' + JSON.stringify(existing, null, 2));
    process.exit(1);
  }
  console.log(`docs/release.json verified against ${installerName} and ${zipName}`);
  process.exit(0);
}

if (same) { console.log('docs/release.json already up to date'); process.exit(0); }
fs.writeFileSync(docsRelease, JSON.stringify(next, null, 4) + '\n');
console.log(`docs/release.json updated: tag=${next.tag} installer=${installerSize}B zip=${zipSize}B`);
console.log('commit it and redeploy the GitHub Pages site before publishing the release.');
