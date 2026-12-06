// 唯一事实源：设置页每个可保存字段的名字、类型、默认值和校验。
// 加一个设置 = 在这里加一行 + cpp 对拍测试加一行断言；
// 命令校验、状态校验、模板控件、sync 循环、onChange 白名单、confirmed 初值
// 全部从这张表派生。cpp 端解析器保持手写——它是不受信任页面的安全边界。
export const APPLICATION_SETTINGS_FIELDS = [
  {name:'language',        kind:'enum',      values:['zh-CN','en'], sampleValue:'zh-CN', default:'zh-CN'},
  {name:'balancedMode',    kind:'boolean',   sampleValue:true,  default:true},
  {name:'autostart',       kind:'boolean',   sampleValue:true,  default:true},
  {name:'dynamicWallpaper',kind:'boolean',   sampleValue:false, default:false},
  {name:'interfaceScale',  kind:'integer',   min:50, max:75, sampleValue:75, default:75},
];
// 无值动作（除字段命令外页面可发送的全部命令）。
export const SETTING_ACTIONS_WITHOUT_VALUE = [
  'snapshot','checkUpdate','downloadUpdate','installUpdate',
  'chooseWallpaperDirectory','chooseDataDirectory',
];
export const settingField = name => APPLICATION_SETTINGS_FIELDS.find(f=>f.name===name);
