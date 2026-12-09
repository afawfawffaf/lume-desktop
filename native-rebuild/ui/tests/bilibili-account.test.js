import test from 'node:test';
import assert from 'node:assert/strict';
import {
  BILIBILI_QUALITIES, BILIBILI_QUALITY_CODES, DEFAULT_BILIBILI_ACCOUNT, bestQuality,
  bilibiliLabel, qualityLabel, rowLabel,
  validBilibiliAccountCommand, validBilibiliAccountState,
} from '../bilibili-account-protocol.js';
import {musicSettings} from '../music-settings.js';

const signedIn = cap => ({...DEFAULT_BILIBILI_ACCOUNT, status: 'signed-in', userId: '42', qualityCap: cap});

// The row is the only place the quality ceiling is visible without opening the
// panel, so it has to carry the number. Showing a bare "已登录" was the shipped
// bug: the account was restored correctly and the row still looked anonymous.
test('the account row states the quality ceiling the account unlocked', () => {
  assert.equal(rowLabel(signedIn(80)), '已登录 1080P');
  assert.equal(rowLabel(signedIn(64)), '已登录 720P');
  assert.equal(rowLabel(signedIn(32)), '已登录 480P');
  // Uploads above 1080P are real; the row names them rather than falling back
  // to a bare "已登录".
  assert.equal(rowLabel(signedIn(120)), '已登录 4K');
  assert.equal(rowLabel(signedIn(125)), '已登录 HDR');
  assert.equal(rowLabel(signedIn(127)), '已登录 8K');
});

test('the quality list runs high to low so the default is the top tier', () => {
  const codes = BILIBILI_QUALITY_CODES;
  assert.deepEqual(codes, [127, 125, 120, 116, 112, 80, 64, 32]);
  for (let index = 1; index < codes.length; index++)
    assert.ok(codes[index - 1] > codes[index], `descending at ${index}`);
  // Every label is present and distinct, so the buttons cannot read alike.
  const labels = BILIBILI_QUALITIES.map(([, label]) => label);
  assert.equal(new Set(labels).size, labels.length);
  assert.equal(qualityLabel(120), '4K');
  assert.equal(qualityLabel(0), '');
});

test('a signed-in account defaults to the top tier it can reach', () => {
  assert.equal(bestQuality(127), 127);
  assert.equal(bestQuality(120), 120);
  // A ceiling between two tiers lands on the lower one.
  assert.equal(bestQuality(119), 116);
  assert.equal(bestQuality(81), 80);
  // Anonymous callers get 480P.
  assert.equal(bestQuality(32), 32);
  assert.equal(bestQuality(0), 32);
});

test('the row label reads the state it is given, not a stale module copy', () => {
  assert.equal(rowLabel({...DEFAULT_BILIBILI_ACCOUNT, status: 'waiting'}), '等待扫码');
  assert.equal(rowLabel({...DEFAULT_BILIBILI_ACCOUNT, status: 'scanned'}), '等待扫码');
  assert.equal(rowLabel({...DEFAULT_BILIBILI_ACCOUNT, status: 'signed-out'}), '未登录');
  assert.equal(rowLabel({...DEFAULT_BILIBILI_ACCOUNT, status: 'expired'}), '未登录');
});

test('the settings panel renders the account row with its live status', () => {
  const markup = musicSettings({loaded: true}, undefined, 'globalSettings', undefined, signedIn(64));
  assert.match(markup, /data-music-bilibili-open/);
  assert.match(markup, /data-bilibili-status="signed-in"/);
  assert.match(markup, /已登录 720P/);
});
test('every offered quality is one the wire accepts', () => {
  for (const [qn] of BILIBILI_QUALITIES) {
    assert.equal(validBilibiliAccountCommand('setQuality', {value: qn}), true, `qn ${qn}`);
    assert.equal(validBilibiliAccountState({
      version: 1, type: 'bilibili-account-state', status: 'signed-in',
      qrUrl: '', userId: '1', qualityCap: qn, detail: '',
    }), true, `state cap ${qn}`);
  }
  // Anything else is refused before it reaches the shell.
  for (const qn of [0, 16, 48, 74, 96, 100, 4.5, '80', null]) {
    assert.equal(validBilibiliAccountCommand('setQuality', {value: qn}), false, `qn ${qn}`);
  }
});

test('commands carry no extra fields and the session cookie never appears', () => {
  for (const action of ['begin', 'cancel', 'signOut']) {
    assert.equal(validBilibiliAccountCommand(action, {}), true, action);
    assert.equal(validBilibiliAccountCommand(action, {value: 1}), false, `${action} with a value`);
  }
  const frame = {version: 1, type: 'bilibili-account-state', ...signedIn(80), qrUrl: '', detail: ''};
  assert.equal(validBilibiliAccountState(frame), true);
  // A frame carrying a credential is rejected outright rather than ignored.
  assert.equal(validBilibiliAccountState({...frame, sessData: 'x'}), false);
  assert.equal(validBilibiliAccountState({...frame, cookie: 'x'}), false);
});

test('the state frame rejects anything the shell could not have meant', () => {
  const base = {version: 1, type: 'bilibili-account-state', status: 'signed-in', qrUrl: '', userId: '1', qualityCap: 80, detail: ''};
  assert.equal(validBilibiliAccountState(base), true);
  assert.equal(validBilibiliAccountState({...base, version: 2}), false);
  assert.equal(validBilibiliAccountState({...base, status: 'nope'}), false);
  assert.equal(validBilibiliAccountState({...base, qualityCap: 48}), false);
  assert.equal(validBilibiliAccountState({...base, qrUrl: 'x'.repeat(2049)}), false);
  assert.equal(validBilibiliAccountState({...base, userId: 'x'.repeat(33)}), false);
  assert.equal(validBilibiliAccountState({...base, detail: 'x'.repeat(129)}), false);
  assert.equal(validBilibiliAccountState({...base, type: 'music-mv-state'}), false);
});

test('the dialog status label stays short: the panel states the account, not the ceiling', () => {
  assert.equal(bilibiliLabel(signedIn(80)), '已登录');
  assert.equal(bilibiliLabel({...DEFAULT_BILIBILI_ACCOUNT, status: 'waiting'}), '等待扫码');
  assert.equal(bilibiliLabel({...DEFAULT_BILIBILI_ACCOUNT, status: 'expired'}), '二维码已过期');
  assert.equal(bilibiliLabel({...DEFAULT_BILIBILI_ACCOUNT, status: 'failed'}), '登录失败');
});

// The quality picker must not be a <select>: settings-choice.js rewrites every
// native select into a hidden source plus its own trigger, and inside this dialog
// the rewritten control measured 0x0 -- visible in the DOM, impossible to click.
test('the quality picker avoids the shared select decorator', async () => {
  const {readFile} = await import('node:fs/promises');
  const source = await readFile(new URL('../bilibili-account.js', import.meta.url), 'utf8');
  assert.doesNotMatch(source, /<select[^>]*data-bilibili-quality/,
    'the picker must not render a native select');
  assert.match(source, /data-bilibili-quality="\$\{qn\}"/,
    'the picker renders one button per quality');
});

// A failed MV must say why. The row used to stay blank on failure, so "some MVs
// just don't play" was indistinguishable from "nothing was found" or "offline".
test('a failed MV reports its reason instead of leaving the row blank', async () => {
  const {updateMusicMv, DEFAULT_MUSIC_MV} = await import('../music-settings.js');
  // A minimal stand-in for the settings subtree: one detail element, and empty
  // node lists for everything else updateMusicMv touches.
  const detail = {hidden: true, textContent: '', dataset: {}};
  const root = {
    querySelector: sel => (sel === '[data-music-mv-detail]' ? detail : null),
    querySelectorAll: () => [],
  };

  const failed = {...DEFAULT_MUSIC_MV, enabled: true, status: 'failed', detail: 'cdn-too-large'};
  updateMusicMv(root, failed);
  assert.equal(detail.hidden, false, 'the row is visible on failure');
  assert.match(detail.textContent, /太大/, 'a size failure says the file is too large');
  assert.equal(detail.dataset.mvFailed, 'true');

  const offline = {...DEFAULT_MUSIC_MV, enabled: true, status: 'failed', detail: 'cdn-unreachable'};
  updateMusicMv(root, offline);
  assert.match(detail.textContent, /连不上/, 'a network failure says so');

  // A ready MV names the video instead.
  const ready = {...DEFAULT_MUSIC_MV, enabled: true, status: 'ready', title: '晴天', author: '周杰伦'};
  updateMusicMv(root, ready);
  assert.match(detail.textContent, /晴天/);
  assert.equal(detail.dataset.mvFailed, 'false');
});
