import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';

const version = '1.1.6';
const numericVersion = '1,1,6,0';
const read = relative => fs.readFileSync(new URL(`../../${relative}`, import.meta.url), 'utf8');

test('PowerShell scripts with non-ASCII content carry a UTF-8 BOM', () => {
  // Windows PowerShell 5.1 reads BOM-less files as ANSI/GBK, which garbles
  // Chinese strings (release-note text, filenames) — see the 1.1.6 packaging
  // incident. Any .ps1 containing non-ASCII bytes must declare a BOM so the
  // parser picks UTF-8 regardless of the host's default codepage.
  const roots = ['tools/release', 'tests/scripts'];
  const scanned = [];
  const hasBom = bytes => bytes.length >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf;
  const hasNonAscii = bytes => bytes.some(b => b > 0x7f);
  const walk = dir => {
    for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
      const full = path.join(dir, entry.name);
      if (entry.isDirectory()) { walk(full); continue; }
      if (!entry.name.toLowerCase().endsWith('.ps1')) continue;
      const bytes = fs.readFileSync(full);
      const relative = path.relative(new URL('../../', import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, '$1'), full).replaceAll('\\\\', '/');
      scanned.push(relative);
      if (hasNonAscii(bytes)) {
        assert.ok(hasBom(bytes), `${relative} contains non-ASCII text but no UTF-8 BOM`);
      }
    }
  };
  for (const root of roots) walk(new URL(`../../${root}`, import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, '$1'));
  assert.ok(scanned.length >= 5, `expected to scan the release/test scripts, found ${scanned.length}`);
});

test('build and update policy identify the 1.1.6 release', () => {
  assert.equal(read('CMakeLists.txt').match(/project\(LumeNativeRebuild VERSION ([\d.]+)/)?.[1], version);
  assert.equal(read('core/application_settings/application_settings.h').match(/CurrentVersion\[\] = "([\d.]+)"/)?.[1], version);
});

test('Windows numeric and display resource versions match the new release', () => {
  const resource = read('platform/windows/lume_app.rc');
  assert.equal(resource.match(/FILEVERSION\s+([\d,]+)/)?.[1], numericVersion);
  assert.equal(resource.match(/PRODUCTVERSION\s+([\d,]+)/)?.[1], numericVersion);
  for (const field of ['FileVersion', 'ProductVersion']) {
    assert.equal(resource.match(new RegExp(`VALUE "${field}", "([\\d.]+)"`))?.[1], version);
  }
});

test('installer and package outputs cannot overwrite the accepted old installer', () => {
  const installer = read('packaging/LumeSetup.iss');
  assert.equal(installer.match(/^AppVersion=([\d.]+)/m)?.[1], version);
  assert.equal(installer.match(/^VersionInfoVersion=([\d.]+)/m)?.[1], version);
  assert.equal(installer.match(/^VersionInfoProductVersion=([\d.]+)/m)?.[1], version);
  assert.ok(installer.includes(`"LumeSetup-${version}"`));
  const script = read('tests/scripts/package-original-pages.ps1');
  assert.ok(script.includes(`$outputName = 'LumeSetup-${version}.exe'`));
  assert.ok(script.includes(`previous-LumeSetup-${version}.exe`));
  assert.doesNotMatch(script, /LumeSetup-1\.0\.2\.1/);
});

test('settings, preview and HTTP client identities use the new release', () => {
  for (const relative of [
    'ui/application-settings.js',
    'platform/windows/native_home_window.cpp',
    'platform/windows/application_settings/update_transport.cpp',
    'platform/windows/weather/weather_http.cpp',
    'platform/windows/wallpaper/download.cpp',
    'core/weather/weather_provider.cpp',
    'core/weather/weather_location.cpp'
  ]) {
    const source = read(relative);
    assert.ok(source.includes(version), relative);
    assert.doesNotMatch(source, /1\.0\.2\.1/, relative);
  }
  const acceptanceTitle = read('packaging/AcceptanceNotes-seven-features.txt').split(/\r?\n/, 1)[0];
  assert.ok(acceptanceTitle.startsWith(`Lume ${version} - `));
});

test('protected playback audit stays inside the new workspace', () => {
  const audit = read('tests/unit/wallpaper_protected_playback_test.cpp');
  assert.ok(audit.includes('lume1.0.3\\\\native-rebuild\\\\build-artifacts\\\\wallpaper-library-audit'));
  assert.doesNotMatch(audit, /lume1\.0\.2\.1/);
});
