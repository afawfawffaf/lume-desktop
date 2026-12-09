# 发布门禁（release gate）

## 为什么有这个

v1.1.6 的发布包里，`LumeGlass.dll` 被编译进了一段只存在于开发机的调试代码：

```cpp
fprintf(p, "TL n=%d body=[...] clipped=[...]\n", ...);
FILE* f = fopen("E:\\ceshi\\sbc.trace", "a");   // ← 没有检查 f
fputs(line, f);                                  // ← 客户机上 f == NULL
fclose(f);
```

在客户机器上 `E:\ceshi\` 不存在，`fopen` 返回 `NULL`，`fputs(buf, NULL)` 触发 CRT 参数校验失败，走 `__fastfail(FAST_FAIL_INVALID_ARG)`，进程以 `0xC0000409` 静默退出。

**两个 issue（#2、#3）环境完全不同，但崩在同一偏移 `0x2835c`、同一异常码，就是因为这个。** 任何人装 1.1.6 都会崩。

`__fastfail` 绕过所有 `catch(...)`、VEH 和 `SetUnhandledExceptionFilter`，所以外壳的崩溃处理器什么都记不到 —— 这也解释了为什么没有 Application Error、没有 WER dump。

## 它做什么

`tools/release/release-gate.mjs` 在**任何二进制被打包或发布之前**扫描暂存目录：

| 规则 | 拦什么 | 是否阻塞 |
|---|---|---|
| `debug-literal` | `sbc.trace`、`lyr.trace`、`step.trace`、`ready.trace`、`TL n=%d body=[` 等开发期字面量 | 是 |
| `dev-workspace-path` | 指向 `E:\ceshi\`、`E:\tmp\`、`E:\deepseek\`、`Desktop\`、`Documents\` 的绝对路径 | 是 |
| `unchecked-stdio-stream` | 自研二进制同时导入 `fopen` 和 `fputs`/`fprintf`（提示人工复核是否检查了返回值） | 否（REVIEW） |

### 关键设计：为什么不用「禁止一切绝对路径」

`__FILE__` 会把源码绝对路径编进二进制，而且**和构建配置无关**。已发布的 1.1.5 里就带着：

```
E:\ceshi\source\native-rebuild\platform\windows\material\glass-capture.h
E:\ceshi\source\native-rebuild\platform\windows\material\glass-scene.h
```

这两条 1.1.5 就有、用户也没反馈问题，属于可接受基线。所以规则是：**以已知代码后缀（`.h`/`.cpp`/…）结尾的路径放行，其余拦截**。这样既能拦住 `sbc.trace`，又不会退回到「连 1.1.5 都过不了」的状态。

### 第三方运行时为什么豁免

`mpv.exe`、`libcrypto-3.dll`、`python314.dll` 合法使用 `fopen`，而且我们不改它们 —— 它们靠打包脚本里的 SHA-256 固定版本。所以 `unchecked-stdio-stream` 只对 `Lume*` 或 `lume-*` 开头的自研产物生效。

## 接在哪

| 脚本 | 位置 | 作用 |
|---|---|---|
| `tools/release/Package-CompletePortable.ps1` | `Compress-Archive` 之前 | 便携版 zip |
| `tools/release/Package-LxSyncUpdate.ps1` | `Compress-Archive` 之前 | LX 更新包 |
| `tools/release/Publish-Local.ps1` | 写入部署记录之前 | 本机发布/部署 |
| `tests/scripts/package-original-pages.ps1` | 调用 `ISCC.exe` 之前 | 安装包 exe |
| `.github/workflows/source-checks.yml` | CI | 每次 push/PR 跑规则单测 |

全部在**产出物生成之前**，所以污染包不会落地成文件。

## 手动跑

```powershell
node native-rebuild/tools/release/release-gate.mjs <暂存目录>
```

- `exit 0` — 干净，可以打包
- `exit 1` — 有阻塞项，打包脚本会 `throw`
- `exit 2` — 参数错误或目录不存在

输出会给出 `文件 @字节偏移 [规则] 证据`，失败即定位。

## 单测

```powershell
node --test native-rebuild/ui/tests/release-gate.test.js
```

8 个用例，其中一个直接用 1.1.6 的真实字节模式做回归，另一个用 1.1.5 的 `__FILE__` 基线防误杀。

## 已知局限

1. **只扫字符串，不做反汇编。** `unchecked-stdio-stream` 是启发式，只看导入表，不能证明某个具体调用点没检查返回值。它标 REVIEW 而非 BLOCK，就是留给人工判断的。
2. **不覆盖「后门」路径。** 如果有人绕过这些打包脚本直接复制文件给用户，门禁不会生效。真正的保证只能在 CI 出包这条路上。
3. **不检查哈希是否等于 CI 产物。** 这一条需要 CI 先产出并公开哈希，属于后续工作；当前门禁只保证「产物里没有开发痕迹」。

## 相关提交

- 首次引入：发布门禁 + 规则单测 + 四处打包脚本接入 + CI
- 背景：issue #2、issue #3
