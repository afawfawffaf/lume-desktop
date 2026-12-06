const exact = (value, keys) => value !== null && typeof value === "object" &&
  !Array.isArray(value) && keys.length === Object.keys(value).length &&
  keys.every((key) => Object.hasOwn(value, key));
const integer = (value) => Number.isSafeInteger(value) && value >= 0;
const text = (value, max) => typeof value === "string" && value.length <= max &&
  !/[\u0000-\u001f\u007f-\u009f]/u.test(value) &&
  ![...value].some((character) => /^[\ud800-\udfff]$/u.test(character));
const errorCode = (value) => typeof value === "string" && /^[a-z0-9-]{0,64}$/.test(value);

import {APPLICATION_SETTINGS_FIELDS, SETTING_ACTIONS_WITHOUT_VALUE, settingField}
  from "./application-settings-fields.js";

export function validAccountName(value) {
  return text(value, 64) && [...value.trim()].length >= 2 && [...value].length <= 32;
}

export function validAccountCommand(action, fields) {
  if (action === "updateName")
    return exact(fields, ["value"]) && validAccountName(fields.value);
  return ["snapshot", "login", "cancelLogin", "logout", "refresh", "chooseAvatar"].includes(action) &&
    exact(fields, []);
}

// 命令校验按字段表驱动（kind -> 校验规则），表外字段一律拒绝。
const fieldMatchesKind = (field, value) => field.kind === "boolean" ? typeof value === "boolean" :
  field.kind === "enum" ? field.values.includes(value) :
  field.kind === "integer" ? matchesIntegerField(field, value) : false;
const matchesIntegerField = (field, value) =>
  Number.isInteger(value) && value >= field.min && value <= field.max;

export function validApplicationSettingsCommand(action, fields) {
  // previewInterfaceScale 是 interfaceScale 的预览动作，范围判断复用同一张表的 integer 校验。
  if (action === "previewInterfaceScale") {
    const field = settingField("interfaceScale");
    return exact(fields, ["value"]) && matchesIntegerField(field, fields.value);
  }
  const field = APPLICATION_SETTINGS_FIELDS.find((entry) => entry.name === action);
  if (field) return exact(fields, ["value"]) && fieldMatchesKind(field, fields.value);
  return SETTING_ACTIONS_WITHOUT_VALUE.includes(action) && exact(fields, []);
}

function validAvatar(value) {
  return typeof value === "string" && (value === "" ||
    (value.length <= 2_796_244 &&
      /^data:image\/(?:png|jpeg|webp);base64,[A-Za-z0-9+/]+={0,2}$/.test(value)));
}

export function validAccountState(message) {
  if (!exact(message, ["version", "type", "revision", "status", "busy", "error", "profile"]) ||
    message.version !== 1 || message.type !== "account-state" || !integer(message.revision) ||
    !["signed-out", "restoring", "authorizing", "signed-in"].includes(message.status) ||
    typeof message.busy !== "boolean" || !errorCode(message.error)) return false;
  if (message.status !== "signed-in") return message.profile === null;
  const p = message.profile;
  return exact(p, ["id", "displayName", "avatarUrl", "vip", "vipExpiresAt"]) &&
    text(p.id, 512) && p.id.length > 0 && text(p.displayName, 256) &&
    validAvatar(p.avatarUrl) && typeof p.vip === "boolean" && text(p.vipExpiresAt, 64);
}

export function validApplicationSettingsState(message) {
  // 语言在旧宿主的必填 base 里；其余字段为可选兼容（旧宿主缺字段放行），在场才按 kind 校验。
  const base = ["version", "type", "revision", "language", "balancedMode", "autostart", "busy",
    "error", "update"];
  const optionalKeys = APPLICATION_SETTINGS_FIELDS
    .map((field) => field.name)
    .filter((name) => name !== "language" && !base.includes(name));
  // 兼容规则三条：旧宿主可缺任何可选字段；base 字段必须齐全；
  // 两个目录路径要么都不带（旧宿主），要么成对出现并在场才校验。
  const allowed = new Set([...base, ...optionalKeys, "dataDirectory", "wallpaperDirectory"]);
  if (!Object.keys(message).every((key) => allowed.has(key))) return false;
  if (!base.every((key) => Object.hasOwn(message, key))) return false;
  if (Object.hasOwn(message, "dataDirectory") !==
    Object.hasOwn(message, "wallpaperDirectory")) return false;
  for (const field of APPLICATION_SETTINGS_FIELDS) {
    if (field.name === "language") continue;
    if (Object.hasOwn(message, field.name) && !fieldMatchesKind(field, message[field.name]))
      return false;
  }
  // 旧状态不带目录路径；在场才校验，避免宿主升级把页面锁死。
  if (Object.hasOwn(message, "dataDirectory") &&
    !(text(message.dataDirectory, 260) && text(message.wallpaperDirectory, 260))) return false;
  if (message.version !== 1 || message.type !== "app-settings-state" || !integer(message.revision) ||
    !settingField("language").values.includes(message.language) ||
    !["balancedMode", "autostart", "busy"].every((key) => typeof message[key] === "boolean") ||
    !errorCode(message.error)) return false;
  const update = message.update;
  return exact(update, ["status", "version", "progress"]) &&
    ["idle", "checking", "current", "available", "incompatible", "downloading", "ready",
      "installing", "error"].includes(update.status) &&
    text(update.version, 64) && (update.version === "" || /^\d+(?:\.\d+){1,3}$/.test(update.version)) &&
    Number.isFinite(update.progress) && update.progress >= 0 && update.progress <= 100;
}

export function validUpdateNotice(message) {
  return exact(message, ["version","type","kind","updateVersion","error","manual"]) &&
    message.version === 1 && message.type === "app-update-notice" &&
    ["current","incompatible","disabled","error","available"].includes(message.kind) &&
    text(message.updateVersion,64) &&
    (message.kind === "error" ? message.updateVersion === "" : /^\d+(?:\.\d+){1,3}$/.test(message.updateVersion)) &&
    errorCode(message.error) && typeof message.manual === "boolean";
}
