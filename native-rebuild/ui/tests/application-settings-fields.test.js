import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {APPLICATION_SETTINGS_FIELDS, SETTING_ACTIONS_WITHOUT_VALUE}
  from '../application-settings-fields.js';
import {validApplicationSettingsCommand, validApplicationSettingsState} from '../settings-account-protocol.js';

test('字段表覆盖全部命令与状态字段，两端校验由表驱动', () => {
  for (const field of APPLICATION_SETTINGS_FIELDS) {
    assert.equal(validApplicationSettingsCommand(field.name, {value: field.sampleValue}), true,
      `command ${field.name} must be accepted`);
    const state = {version:1,type:'app-settings-state',revision:1,busy:false,error:'',
      update:{status:'idle',version:'',progress:0},
      ...Object.fromEntries(APPLICATION_SETTINGS_FIELDS.map(f=>[f.name,f.sampleValue]))};
    assert.equal(validApplicationSettingsState(state), true,
      `state with ${field.name} must be accepted`);
  }
  assert.equal(validApplicationSettingsCommand('nonexistent',{value:1}), false);
});

test('previewInterfaceScale 复用 interfaceScale 的整数校验，防止两端漂移', () => {
  for (const value of [50,60,75])
    assert.equal(validApplicationSettingsCommand('previewInterfaceScale',{value}), true, String(value));
  for (const value of [49,76,62.5,'60',true,null])
    assert.equal(validApplicationSettingsCommand('previewInterfaceScale',{value}), false, String(value));
});

test('无值动作表与协议白名单一致', () => {
  for (const action of SETTING_ACTIONS_WITHOUT_VALUE)
    assert.equal(validApplicationSettingsCommand(action, {}), true, action);
});

test('每个 boolean/enum 字段都有中英文案键', () => {
  const source=readFileSync(new URL('../application-settings.js',import.meta.url),'utf8');
  for (const field of APPLICATION_SETTINGS_FIELDS) {
    if (field.kind!=='boolean' && field.kind!=='enum') continue;
    for (const key of [field.name,`${field.name}Description`])
      for (const lang of ['zh-CN','en']) {
        const start=source.indexOf(`  '${lang}':{`)>=0?source.indexOf(`  '${lang}':{`):source.indexOf(`  ${lang}:{`);
        const end=source.indexOf('  },',start);
        assert.ok(source.slice(start,end).includes(`${key}:`),
          `${lang} dictionary must contain ${key}`);
      }
  }
});
