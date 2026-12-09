// Release gate: refuse to package or publish any binary that carries developer
// machine artifacts. Added after the 1.1.6 incident, where the shipped
// LumeGlass.dll contained an E:\ceshi\sbc.trace debug trace whose unchecked
// fopen() returned NULL and made fputs() fail fast (0xC0000409) on every
// machine that lacked the developer's local directory.
//
// Design notes:
//  * __FILE__ embeds absolute source paths in debug traces at *any* build level
//    (the 1.1.5 release shipped with E:\ceshi\source\... installed), so a blanket
//    "no absolute path" rule would reject the accepted baseline. Source paths
//    ending in a known code extension are allowed; anything else is not.
//  * Detecting the class of bug, not one literal string: we look for writes to
//    developer-local paths, and for the unsafe stdio call ordering that made the
//    incident fatal (a stream used from fopen without a NULL check).
//  * Every rule reports the exact artifact, offset and evidence so the fix is
//    obvious from the failure message alone.

import fs from 'node:fs';
import path from 'node:path';

const CODE_EXTENSIONS = ['.h', '.hpp', '.hh', '.hxx', '.c', '.cc', '.cpp', '.cxx', '.inl', '.ipp', '.m'];
const TRACE_EXTENSIONS = ['.trace', '.log', '.txt', '.jsonl', '.csv', '.dmp', '.etl'];

// Developer workspace roots that must never appear in a shipping binary.
// Matched case-insensitively against any embedded absolute path or free text.
const FORBIDDEN_ROOTS = [
  /[a-z]:\\ceshi(\\|$)/i,
  /[a-z]:\\tmp\\/i,
  /[a-z]:\\deepseek(\\|$)/i,
  /[a-z]:\\users\\[^\\]+\\desktop\\/i,
  /[a-z]:\\users\\[^\\]+\\documents\\/i,
];

// A path that points at one of the developer's own source files is the
// unavoidable __FILE__ footprint. Anything else under a dev root is a finding.
const isSourceFilePath = text => CODE_EXTENSIONS.some(ext => text.toLowerCase().endsWith(ext));

// Strings that only exist in a debug build or a discarded experiment.
const FORBIDDEN_LITERALS = [
  { pattern: /\bsbc\.trace\b/i, why: 'hardcoded debug trace filename' },
  { pattern: /\blyr[0-9]*\.trace\b/i, why: 'hardcoded debug trace filename' },
  { pattern: /\bstep\.trace\b/i, why: 'hardcoded debug trace filename' },
  { pattern: /\bready\.trace\b/i, why: 'hardcoded debug trace filename' },
  { pattern: /TL n=%d body=\[/i, why: 'development-only layout trace format string' },
];

export function scanBinary(filePath) {
  const bytes = fs.readFileSync(filePath);
  const findings = [];
  const seen = new Set();
  const firstParty = isFirstParty(filePath);

  // Collect NUL-terminated ASCII runs long enough to be a real string.
  const strings = [];
  let start = -1;
  for (let i = 0; i <= bytes.length; i++) {
    const b = i < bytes.length ? bytes[i] : 0;
    const printable = b >= 0x20 && b < 0x7f;
    if (printable) {
      if (start < 0) start = i;
      continue;
    }
    if (start >= 0 && i - start >= 6) strings.push({ offset: start, text: bytes.toString('latin1', start, i) });
    start = -1;
  }

  const add = (rule, offset, evidence, why) => {
    const key = `${rule}\u0000${evidence}`;
    if (seen.has(key)) return;
    seen.add(key);
    findings.push({ rule, offset, evidence, why });
  };

  for (const { offset, text } of strings) {
    // 1. Explicit debug-only literals.
    for (const literal of FORBIDDEN_LITERALS) {
      if (literal.pattern.test(text)) add('debug-literal', offset, truncate(text), literal.why);
    }

    // 2. Absolute paths pointing into a developer workspace.
    for (const match of text.matchAll(/[A-Za-z]:\\[^\s"',;]{2,200}/g)) {
      const candidate = match[0];
      const inDevRoot = FORBIDDEN_ROOTS.some(re => re.test(candidate));
      if (!inDevRoot) continue;
      if (isSourceFilePath(candidate)) continue; // __FILE__ footprint, allowed
      add('dev-workspace-path', offset,
        truncate(candidate),
        TRACE_EXTENSIONS.some(ext => candidate.toLowerCase().endsWith(ext))
          ? 'developer trace/log path written at runtime'
          : 'developer workspace path embedded');
    }
  }

  // 3. The unsafe fopen-then-use sequence that made the incident fatal:
  //    a call result moved straight into the stream argument without a test.
  //    Reported as a warning-shaped finding so a human inspects it. First-party
  //    binaries only; pinned third-party runtimes are hash-verified instead.
  if (firstParty) {
    const unsafe = findUncheckedFopenUse(bytes);
    for (const hit of unsafe) add('unchecked-stdio-stream', hit.offset, truncate(hit.evidence), hit.why);
  }

  return findings;
}

// Mini pattern scan. We only need to know whether a module uses fopen at all and
// then feeds its return value into an fputs/fprintf/fwrite/fclose-family call
// without an intervening conditional. Full disassembly is out of scope here; the
// goal is to surface the module for review, not to prove a specific call site.
function findUncheckedFopenUse(bytes) {
  const hits = [];
  const ascii = bytes.toString('latin1');
  const importsFopen = /\bfopen\b|_wfopen|fopen_s/.test(ascii);
  const importsWrite = /\bfputs\b|\bfprintf\b|\bfwrite\b|\bfputc\b/.test(ascii);
  if (!importsFopen || !importsWrite) return hits;
  // A binary that imports raw fopen (not fopen_s) and writes to the stream is a
  // candidate. fopen_s returns errno_t and is safe by construction.
  if (/\bfopen_s\b|_wfopen_s/.test(ascii) && !/\x00fopen\x00|\x00_wfopen\x00/.test(ascii)) return hits;
  hits.push({
    offset: ascii.indexOf('fopen'),
    evidence: 'module imports fopen and stream writers',
    why: 'raw fopen + fputs/fprintf: verify every fopen result is NULL-checked before use',
  });
  return hits;
}

const truncate = text => (text.length > 160 ? text.slice(0, 157) + '...' : text);

// Files we scan inside a staged payload.
export function isBinaryArtifact(filePath) {
  const ext = path.extname(filePath).toLowerCase();
  return ['.exe', '.dll', '.sys', '.scr', '.cpl', '.ocx', '.node', '.pyd'].includes(ext);
}

// First-party binaries are the ones this repository builds. Third-party
// runtimes (mpv, OpenSSL, CPython, WebView2) legitimately use raw fopen and are
// pinned by hash in the packaging scripts instead; the source-level heuristic
// below would only produce unactionable noise for them. Every first-party
// artifact is named Lume* or lume-*; no third-party runtime in the payload is.
export function isFirstParty(filePath) {
  return /^lume/i.test(path.basename(filePath));
}

export function scanTree(root) {
  const results = [];
  const walk = dir => {
    for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
      const full = path.join(dir, entry.name);
      if (entry.isDirectory()) { walk(full); continue; }
      if (!isBinaryArtifact(full)) continue;
      const findings = scanBinary(full);
      if (findings.length) results.push({ file: full, findings });
    }
  };
  walk(root);
  return results;
}

export function formatReport(reports, root) {
  const lines = [];
  let blocking = 0;
  for (const report of reports) {
    const relative = path.relative(root, report.file).replaceAll('\\', '/');
    for (const finding of report.findings) {
      const isBlocking = finding.rule !== 'unchecked-stdio-stream';
      if (isBlocking) blocking++;
      lines.push(
        `${isBlocking ? 'BLOCK' : 'REVIEW'} ${relative} @0x${finding.offset.toString(16)}` +
        ` [${finding.rule}] ${finding.evidence}\n         ${finding.why}`);
    }
  }
  return { text: lines.join('\n'), blocking, total: reports.reduce((n, r) => n + r.findings.length, 0) };
}

// CLI: node release-gate.mjs <staged-directory>
if (import.meta.url === `file://${process.argv[1]?.replaceAll('\\', '/')}` ||
    process.argv[1]?.endsWith('release-gate.mjs')) {
  const target = process.argv[2];
  if (!target) {
    console.error('usage: node release-gate.mjs <staged-payload-directory>');
    process.exit(2);
  }
  if (!fs.existsSync(target)) {
    console.error(`release gate: payload directory not found: ${target}`);
    process.exit(2);
  }
  const reports = scanTree(target);
  if (!reports.length) {
    console.log(`release gate: clean (${target})`);
    process.exit(0);
  }
  const summary = formatReport(reports, target);
  console.error(summary.text);
  console.error('');
  console.error(`release gate: ${summary.blocking} blocking finding(s), ${summary.total} total`);
  process.exit(summary.blocking > 0 ? 1 : 0);
}
