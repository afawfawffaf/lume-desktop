import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {
  scanBinary, scanTree, formatReport, isFirstParty, isBinaryArtifact,
} from '../../tools/release/release-gate.mjs';

// Regression tests for the release gate added after the 1.1.6 incident: the
// published LumeGlass.dll carried an E:\ceshi\sbc.trace debug trace whose
// unchecked fopen() returned NULL on customer machines, so fputs(buf, NULL)
// fast-failed with 0xC0000409 on every start.

const temporary = () => fs.mkdtempSync(path.join(os.tmpdir(), 'lume-release-gate-'));

// Builds a minimal PE-shaped file. The gate only reads strings, so a header is
// not needed; these fixtures encode exactly the byte patterns under test.
function writeFixture(dir, name, strings) {
  const body = Buffer.concat([
    Buffer.alloc(16),
    ...strings.map(s => Buffer.concat([Buffer.from(s, 'latin1'), Buffer.from([0])])),
    Buffer.alloc(16),
  ]);
  const file = path.join(dir, name);
  fs.writeFileSync(file, body);
  return file;
}

test('blocks the exact 1.1.6 defect: hardcoded trace path and format string', () => {
  const dir = temporary();
  try {
    const dll = writeFixture(dir, 'LumeGlass.dll', [
      'TL n=%d body=[%ld,%ld,%ld,%ld] clipped=[%ld,%ld,%ld,%ld]',
      'a',
      'E:\\ceshi\\sbc.trace',
    ]);
    const findings = scanBinary(dll);
    const rules = findings.map(f => f.rule);
    assert.ok(rules.includes('debug-literal'), 'format string and trace name are blocking literals');
    assert.ok(rules.includes('dev-workspace-path'), 'developer path is blocking');
    const evidence = findings.map(f => f.evidence).join('\n');
    assert.match(evidence, /TL n=%d/, 'reports the format string so the fix is obvious');
    assert.match(evidence, /sbc\.trace/, 'reports the trace path');
    assert.ok(findings.every(f => Number.isInteger(f.offset)), 'every finding carries a byte offset');
  } finally { fs.rmSync(dir, { recursive: true, force: true }); }
});

test('accepts the accepted baseline: __FILE__ source paths are not blocking', () => {
  const dir = temporary();
  try {
    // The 1.1.5 release shipped with these embedded and was accepted, so the
    // gate must not reject the same footprint now.
    const dll = writeFixture(dir, 'LumeGlass.dll', [
      'E:\\ceshi\\source\\native-rebuild\\platform\\windows\\material\\glass-capture.h',
      'E:\\ceshi\\source\\native-rebuild\\platform\\windows\\material\\glass-scene.h',
      'D:\\Windows Kits\\10\\Include\\10.0.26100.0\\um\\winnt.h',
    ]);
    assert.deepEqual(scanBinary(dll), []);
  } finally { fs.rmSync(dir, { recursive: true, force: true }); }
});

test('rejects developer workspace paths that are not source files', () => {
  const dir = temporary();
  try {
    for (const bad of [
      'E:\\ceshi\\lyr.trace',
      'E:\\ceshi\\step.trace',
      'E:\\tmp\\glass-diag\\material.log',
      'E:\\deepseek\\dsh-Lume\\capture.py',
      'C:\\Users\\someone\\Desktop\\notes.txt',
    ]) {
      const dll = writeFixture(dir, 'LumeShell.exe', [bad]);
      const findings = scanBinary(dll);
      assert.ok(findings.length > 0, `must block ${bad}`);
      assert.ok(findings.some(f => f.rule === 'dev-workspace-path'), `dev-workspace-path for ${bad}`);
    }
  } finally { fs.rmSync(dir, { recursive: true, force: true }); }
});

test('a clean first-party binary produces no findings', () => {
  const dir = temporary();
  try {
    const dll = writeFixture(dir, 'LumeGlass.dll', [
      'InitializeAndRun', 'FactoryAndAdapter', 'DCompInit', 'ResourceInit',
      'MaterialState', 'CaptureBorderlessPermission',
    ]);
    assert.deepEqual(scanBinary(dll), []);
  } finally { fs.rmSync(dir, { recursive: true, force: true }); }
});

test('third-party runtimes are exempt from the source-level stdio heuristic', () => {
  const dir = temporary();
  try {
    // mpv/OpenSSL legitimately import fopen and are pinned by hash instead.
    const crypto = writeFixture(dir, 'libcrypto-3.dll', ['fopen', 'fputs', 'fwrite']);
    assert.deepEqual(scanBinary(crypto).filter(f => f.rule === 'unchecked-stdio-stream'), []);
    // A first-party module importing both is surfaced for review.
    const firstParty = writeFixture(dir, 'LumeGlass.dll', ['fopen', 'fputs', 'fwrite']);
    assert.ok(scanBinary(firstParty).some(f => f.rule === 'unchecked-stdio-stream'),
      'first-party fopen+fputs is surfaced');
  } finally { fs.rmSync(dir, { recursive: true, force: true }); }
});

test('scanTree walks binaries and skips non-executable payload files', () => {
  const dir = temporary();
  try {
    const nested = path.join(dir, 'wallpaper-runtime');
    fs.mkdirSync(nested, { recursive: true });
    writeFixture(dir, 'LumeShell.exe', ['E:\\ceshi\\bad.trace']);
    writeFixture(nested, 'lume-mpv-stream.dll', ['E:\\ceshi\\worse.trace']);
    fs.writeFileSync(path.join(dir, 'ui.js'), 'E:\\ceshi\\not-a-binary.trace');
    fs.writeFileSync(path.join(dir, 'README.md'), 'E:\\ceshi\\ignored.trace');
    const reports = scanTree(dir);
    const files = reports.map(r => path.basename(r.file)).sort();
    assert.deepEqual(files, ['LumeShell.exe', 'lume-mpv-stream.dll'],
      'only executable artifacts are scanned');
  } finally { fs.rmSync(dir, { recursive: true, force: true }); }
});

test('report separates blocking findings from advisory ones and fails the build', () => {
  const dir = temporary();
  try {
    const dll = writeFixture(dir, 'LumeShell.exe', ['E:\\ceshi\\sbc.trace', 'fopen', 'fputs']);
    const reports = scanTree(dir);
    const summary = formatReport(reports, dir);
    assert.ok(summary.blocking >= 1, 'developer path blocks the release');
    assert.match(summary.text, /^BLOCK /m, 'blocking lines are labelled BLOCK');
    assert.match(summary.text, /^REVIEW /m, 'advisory lines are labelled REVIEW');
    assert.match(summary.text, /LumeShell\.exe/, 'report names the artifact');
  } finally { fs.rmSync(dir, { recursive: true, force: true }); }
});

test('artifact classification matches the packaging payload', () => {
  assert.ok(isBinaryArtifact('LumeShell.exe'));
  assert.ok(isBinaryArtifact('LumeGlass.dll'));
  assert.ok(!isBinaryArtifact('ui.js'));
  assert.ok(!isBinaryArtifact('LumeGlass.NOTICE'));
  assert.ok(isFirstParty('LumeGlass.dll'));
  assert.ok(isFirstParty('lume-mpv-stream.dll'));
  assert.ok(!isFirstParty('mpv.exe'));
  assert.ok(!isFirstParty('python314.dll'));
});
