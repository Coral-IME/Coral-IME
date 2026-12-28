# 构建与演示

## 当前干净基线（2026-10-21）

提交 `d240364` 独立检出后，x64 Release 与 Debug 从空目录完整构建、客户端默认测试各 69/69 通过；系统 Python 3.13.3、自制演示 36 个文件的清单及跨配置校验通过。可选服务端另验 30/30。详见 [基线及复跑命令](build-baseline.md)。该证据仅对应上述提交，后续改动另记。

已验证 Windows x64、VS 2019、安装的 Windows SDK、Debug 与 Release。README 提供预设命令。依赖在候选内从源码编译；第六批 D 诊断使用 SDK 声明并从系统目录动态加载 DbgHelp，无需旧预编译导入库。系统接口见 [Microsoft 文档](https://learn.microsoft.com/en-us/windows/win32/api/minidumpapiset/nf-minidumpapiset-minidumpwritedump)，运行边界见 [本地诊断](local_diagnostics.md)。

ZIP 使用 [miniz 3.1.2](https://github.com/richgel999/miniz/releases/tag/3.1.2)。固定提交、文件来源和 SHA-256 见 `third_party/miniz/UPSTREAM.json`，不再需要原 zip-utils 预编译库。

## 程序版本

源码默认程序版本为 **1.0.0.3**，由 `src/platform/windows/coralpinyin/CMakeLists.txt` 注入版本资源；资源脚本的回退值相同。可通过 `-DCORAL_APP_VERSION=x.y.z.w` 显式覆盖。已有构建树的覆盖值会保留，核对缓存后再构建；旧 1.0.0.1 下载测试包不代表当前源码默认版本。

打包脚本的 `--version` 必须与本次编译版本一致，脚本会写入包内 `config/coralpinyinConfig.ini`；不能把公共配置模板的占位版本当作正式包版本。

已离线生成并验证的 CSLM0001 模型可通过 `tools/release/package_windows.py --precompiled-tables-dir <配套二进制目录>` 打包。目录须同时含 `mainlexicon.coral` 和 `languagemodel.coral`。默认生成CSTPACK1无损紧凑包，安装端由`coral_table_restore.exe`还原；打包前运行相同工具核对两份文件的SHA-256与原生加载，不从旧CSV重新计算模型。辅助运行资源仍须由完整外置运行包提供。`--compact-tables-bundle`可复用显式紧凑包，但仍须完成原生还原和摘要核验；`--precompiled-tables-storage direct`仅供直接携带二进制的诊断对照。格式及失败处理见[紧凑运行资源](compact_runtime_tables.md)。

## 开关

| CMake 变量 | 默认值 | 用途 |
|---|---|---|
| `BUILD_TESTING` | ON | 编译并注册默认测试 |
| `CORAL_BUILD_DEMO_DATA` | ON | 从自制输入生成演示资源 |
| `CORAL_RUNTIME_DATA_DIR` | 空 | 构建时复制的外置运行包 |
| `CORAL_ENABLE_OFFICIAL_DATA_TESTS` | OFF | 额外注册正式数据回归 |
| `CORAL_TEST_DATA_DIR` | 空 | 正式回归的资源根目录 |
| `CORAL_UPDATE_SERVER_SOURCE_DIR` | 客户端仓库同级的 `server-side` | 可选的更新服务端仓库，用于跨仓库契约和服务端测试 |
| `CORAL_ENABLE_UPDATES` | ON | 启用官网更新检查/下载；离线构建显式设为 OFF |
| `CORAL_UPDATE_SERVICE_BASE_URL` | `https://coralime.cn` | 更新服务的 HTTPS 主机/基础路径；关闭更新使用上述独立开关 |
| `CORAL_LEXICON_SERVICE_BASE_URL` | 空 | 在线词库独立 HTTPS 主机/基础路径，空时不创建请求；无旧地址回退 |

只编译代码：

```powershell
cmake -S . -B build/code-only -G "Visual Studio 16 2019" -A x64 -DBUILD_TESTING=OFF -DCORAL_BUILD_DEMO_DATA=OFF
cmake --build build/code-only --config Release
```

外置运行包传 `-DCORAL_RUNTIME_DATA_DIR=C:/path/to/runtime`，该目录包含 `data/` 与 `config/`。配置阶段指出缺少的核心资源；此检查不替代完整清单、格式版本与运行回归。

## Windows 安装包

正式词库与演示版各生成两个独立的 Windows 安装器。64 位 Windows 10 及以上使用 `package_windows.py` 生成的普通包。Windows 7 SP1 x64 使用 `package_win7.py` 生成的离线包，包含 v142 兼容组件，支持全新安装，后续版本需手动下载。

`demo_release.py bundle` 通过 `--package-dir` 收集普通包，通过 `--win7-package-dir` 和 `--runtime-dir` 一并收集 Win7 包。收集时核对发行类型、版本、资源清单、词库和模型摘要。发行目录保留两个 EXE 和两份包清单，`BUILD_INFO.json` 分别记录两个下载文件。用 CSV 生成的资源需和各自构建工具配对，可分别生成。带预编译表的正式词库可共用同一运行资源。

正式流程分别同步普通包和 Win7 兼容包，客户端自动更新只使用普通包。Win7 可在官网或 GitHub Release 下载。

## Windows 7 SP1 x64 兼容构建

`CORAL_WIN7_COMPAT` 默认关闭。只在独立目录显式开启，避免 CMake 缓存影响常规发行构建。x64 系统中，32 位应用使用同一兼容配置生成的 x86 TSF，两个架构的组件不要与普通版混装。

```powershell
$version = "1.0.0.21"
cmake --preset win-x64-release -B build/win7-x64 -DCORAL_WIN7_COMPAT=ON -DCORAL_ENABLE_UPDATES=OFF "-DCORAL_APP_VERSION=$version"
cmake --build build/win7-x64 --config Release
cmake --preset win-x86-release -B build/win7-x86 -DCORAL_WIN7_COMPAT=ON -DCORAL_ENABLE_UPDATES=OFF "-DCORAL_APP_VERSION=$version"
cmake --build build/win7-x86 --config Release --target coraltsf32
python tools/checks/run_all.py --build-dir build/win7-x64 --configuration Release --no-build
```

兼容版编译时移除应用容器专用接口和权限项。引擎管道及候选窗管道仍按当前用户、系统账户和完整性级别隔离。服务管道、配置互斥量和词库共享资源沿用各自原有的桌面访问权限。普通版不增加运行时系统判断。

兼容版主程序和独立候选窗按系统 DPI 缩放，不支持逐显示器独立缩放。TSF 沿用宿主的 DPI 感知级别。向独立渲染器发送候选窗位置时，若宿主未感知 DPI，则尝试把光标矩形转换为物理坐标。进程内显示沿用宿主坐标。

使用开发者 PowerShell 中的 `dumpbin.exe` 核对静态依赖和 TSF 导出。`--require-win7` 在发现已知启动障碍时返回失败。静态检查和模拟缩放测试无法替代 Windows 7 SP1 实机验收。当前安装包仅供开发验证。

```powershell
python tools/checks/check_win7_imports.py --dumpbin (Get-Command dumpbin.exe).Source --x64-dir build/win7-x64/coralpinyin/Release --x86-tsf build/win7-x86/coralpinyin/Release/coraltsf32.dll --include-helpers --require-win7
```

### 生成 Win7 独立测试安装包

在 VS 2019 x64 开发者 PowerShell 中使用上面两棵 Release 构建树。安装器使用 NSIS 3.08，构建主机还需要完整 7-Zip 来验证解包文件。仅接受 VS 2019 v142 的微软签名离线运行库 14.29.30157.0，两个架构的 SHA-256 固定在打包脚本中。以下命令使用公开演示词库，新建的输出目录必须为空。

```powershell
$bin = "build/win7-x64/coralpinyin/Release"
$redist = Join-Path $env:VCToolsRedistDir "."
$nsis = (Get-Command makensis.exe).Source
python tools/data/prepare_demo_source.py --output-dir build/win7-demo-source
python tools/data/build_runtime.py --source-dir build/win7-demo-source --output-dir build/win7-demo-runtime --resource-compiler "$bin/coral_resource_compiler.exe" --lexicon-builder "$bin/coral_lexicon_builder.exe" --bundle-decoder "$bin/coral_bundle_decoder.exe" --data-version demo-v1 --engine-version (git rev-parse HEAD)
python tools/release/package_win7.py --x64 build/win7-x64 --x86 build/win7-x86 --runtime build/win7-demo-runtime --redist "$redist" --dumpbin (Get-Command dumpbin.exe).Source --makensis "$nsis" --output build/win7-package --version "$version" --demo
$env:CORAL_WIN7_PACKAGE_DIR = "build/win7-package"
$env:CORAL_7ZIP = "C:\Program Files\7-Zip\7z.exe"
python tests/release/test_win7_package.py -v
```

兼容包关闭自动更新。打包入口复用资源、模型、许可和版本检查，再独立编译安装辅助程序、生成词库启动索引并记录 `win7-manifest.json`。使用 `--tables` 时会核对预编译词库和模型的配对及原生加载。Win7 安装器整体压缩包内文件，安装时直接解包两张原始词库表。正式词库包须单独完成安装验收。

### Win7 联网与系统功能

- **网络与证书** 仅 Win7 构建把内置 curl 的目标系统设为 6.1。翻译、语音和在线词库使用 Schannel，要求 TLS 1.2 或更高版本，保留证书链、主机名与吊销检查。安装器不修改系统 TLS 策略，也不导入根证书。若连接失败，先检查时钟、系统更新、受信任根证书和 TLS 1.2 可用性。系统策略或服务器不兼容时保留本地输入能力。详见 [Microsoft 的 Schannel 协议支持表](https://learn.microsoft.com/en-us/windows/win32/secauthn/protocols-in-tls-ssl--schannel-ssp-)。
- **翻译与语音** 默认关闭，仍需用户自行配置相应服务。安全连接失败会显示检查提示，翻译按 Esc 返回输入。语音保留原有录音流程。旧系统优先检测原生插入光标，无法可靠定位时使用原有剪贴板提示。识别失败不把错误内容写入剪贴板。录音驱动、真实账户、远端证书和各应用上屏效果须单独验收。
- **在线词库** 默认未配置服务，不发请求。显式配置独立 HTTPS 服务时，仅允许 HTTPS 重定向，文件下载最多等待 60 秒，下载后仍须通过摘要检查。使用临时下载文件，支持中文路径。
- **更新** Win7 构建默认关闭更新。显式设置 `CORAL_ENABLE_UPDATES=ON` 会停止配置。使用独立构建树，关于页只显示手动安装说明。普通构建继续使用原更新配置。
- **输入法设置与迁移** 默认输入法按钮打开 Windows 7 的“区域和语言”，用户自行选择“键盘和语言”→“更改键盘”。外部词库迁移工具按注册表视图查找 Python。Win7 可使用带 Tkinter 的 [Python 3.8](https://docs.python.org/3.9/using/windows.html)，安装包不捆绑 Python。也可以在其他电脑上转换，在 Win7 直接导入 TSV。

以下测试在构建机执行。第一项使用离线样本。第二项需 OpenSSL 命令行工具，临时证书只供本机回环服务器使用。测试会检查三个请求均拒绝不可信证书，且没有提交应用数据。

```powershell
ctest --test-dir build/win7-x64 -C Release --output-on-failure -R "win7_network_policy|online_lexicon_lifecycle|speech_windows_runtime|translation_controller|ime_migration|settings_dpi|update_agent_disabled"
python tests/win7_compat/https_loopback.py --probe build/win7-x64/coralpinyin/Release/win7_network_test.exe
```

### Win7 安装验收

在独立的 Windows 7 SP1 x64 桌面系统中使用测试账户，先建立可还原的系统快照。安装与卸载需要管理员权限，目标机无需 Python 或 PowerShell。系统需具备适用的系统更新及通用 CRT 支持。若运行库要求重启，先重启再安装。包内两个共享运行库不会随输入法卸载。

Win7 专版的 TSF 注册和反注册入口不启动异步日志线程，避免注册进程卸载 DLL 时等待后台线程。输入法正常激活时仍按原配置记录日志。静默安装用 `/S`，须等待安装进程退出并检查退出码。仅看到 32 位注册项或 `--check-profile` 返回 0 仍不能判定安装成功。验收时同时记录两个位数的注册路径、语言配置和服务状态，禁止通过强制结束注册进程来判定成功。

1. 测试干净安装。固定目录为 `%ProgramW6432%\CoralPinyin-Win7`，检测到原有注册、目录、同名服务或快捷方式时停止，不做覆盖升级。安装器不拷贝 DLL 到系统目录。
2. 检查 32/64 位 COM 注册都指向该目录，再检查简体中文语言栏与服务。服务须为自动启动且正在运行。普通交互用户只应能查询配置、查询状态和启动服务。安装器校验的是执行注册的用户，若提升时使用其他管理员凭据，须另验登录用户是否启用。
3. 分别在 System32 与 SysWOW64 下的记事本切换输入法，输入 `nihao`、翻页、上屏，检查候选定位和设置入口。注销后重新登录，再用普通用户复测。安装失败时检查详情里的步骤和错误码。若反注册失败则保留文件以便重试。
4. 从控制面板卸载，检查两个注册表视图、语言栏、服务和快捷方式。DLL 被占用时重启后复查。卸载只清理安装清单内文件，保留用户配置与词库。自动化解包验证不执行上述系统变更。

## 独立服务端仓库

更新服务端单独维护和开源，不放进客户端仓库。默认布局为同一目录下的 `public/`（客户端）与 `server-side/`（服务端）；若检出名称或位置不同，配置时传入 `-DCORAL_UPDATE_SERVER_SOURCE_DIR=C:/path/to/server-repository`。

客户端的 `update_notice` 测试始终运行；找到服务端的 `latest.example.json` 时额外验证示例数据。找到服务端实现和测试时注册 `update_notice_server`，其测试使用本机临时端口。只检出客户端仓库时，会明确提示未接入服务端测试，客户端编译和自身回归不依赖服务端目录。

## 演示验证

默认生成主词典、bigram、pbin 索引、英文、部首、笔画、符号、简繁资源、纠错及字符模型。中间文件位于输出树；模型为合成值，不代表正式质量。

单独运行演示测试：

```powershell
ctest --test-dir build/win-x64-debug -C Debug -R "^demo_engine$" --output-on-failure
```

当前客户端默认注册 69 项测试，包含引擎/协议/配置、UI/TSF、语音/翻译/更新、ZIP 互操作、双进程共享配置隔离和演示引擎。可选服务端接入后增加一个 CTest 项。ZIP 由 Python 独立解压核对 Unicode 名称、CRC、压缩内容、空文件及禁止覆盖。隔离检查让两个进程同时持有共享配置并检查内容不串扰。

正式数据测试也由隔离入口启动，公开演示不代表正式输入质量。安装、升级、卸载、签名信任和真实宿主仍需独立发行验收；完整范围见 [候选状态](../CANDIDATE_STATUS.md)及 [维护与验证](maintenance.md)。

## 运行模块

- `coral_update_agent` 使用共用官网 HTTPS 配置；默认可由主程序在用户点击后启动下载，离线构建显式关闭更新。协议与限制见 [更新检测](update_detection.md)、[安装包接受](update_package_acceptance.md)和 [私有更新请求](update_private_channel.md)。
- `coral_lexicon_io` 提供文本词库导入，设置程序和相关回归使用同一实现，不依赖设置 PCH。词典算法和既有失败语义保留，见 [文本导入](lexicon_text_import.md)。
- `coral_lexicon_catalog` 提供在线词库配置；默认未配置而禁用，不自动注册生产定时器。真实运输和文件事务限制见 [在线词库](online_lexicon_catalog.md)。
