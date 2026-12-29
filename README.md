# codex-cli-mcp

用 Node.js 24 和 TypeScript 将本机官方 Codex CLI 封装成六个 MCP 工具。服务只使用 stdio，不监听 HTTP 或 TCP 端口。每次执行启动一个独立 CLI 进程，提示词通过 UTF-8 stdin 传递。调用方只接收任务摘要、最终答复或精简错误。

## 安装与启动

需要 Node.js 24+、npm、Git，以及已在当前用户下完成登录的官方 Codex CLI。**无需固定安装 0.180.0**。建议先使用现有的官方稳定版，按[能力检测](#cli-能力检测)结果判断所需功能是否可用。

### Windows x64 发布包

1. 在 [GitHub Releases](https://github.com/KKqqCat/codex-cli-mcp/releases/latest) 下载文件名以 `-windows-x64.zip` 结尾的压缩包，完整解压到固定目录。包内已编译 MCP 服务和托盘面板，包含 Node 生产依赖和 Qt 运行库，可跳过源码构建。Node.js、Git、Codex CLI 仍需自行安装。
2. 按下方[客户端配置](#antigravity-和通用-mcp-client)填写解压目录中 `dist/index.js` 的绝对路径，重载 MCP。仅启动面板不会启动 MCP 服务。
3. 双击 `monitor\CodexCliMcpConsole.exe` 打开可选的托盘控制台。保留旁边的 DLL 和插件目录。若已有旧版面板在运行，先从托盘退出。

可在下载目录运行 `Get-FileHash .\文件名.zip -Algorithm SHA256`，将结果与同一 Release 的 `SHA256SUMS.txt` 比对。GitHub 自动生成的 Source code 压缩包需要按下一节构建。

### 从源码安装 MCP 服务

```powershell
git clone https://github.com/KKqqCat/codex-cli-mcp.git
Set-Location -LiteralPath .\codex-cli-mcp
where.exe codex
codex --version
npm ci
npm run build
npm test
```

构建产物是 `dist/index.js`。手动调试可用 `npm start`。正常启动后会安静等待 MCP Client 发来 JSON-RPC 请求。配置 MCP 时直接运行 `node` 和入口脚本，避免 npm 的启动提示占用协议标准输出。

### Antigravity 和通用 MCP Client

将 [mcp_config.example.json](./mcp_config.example.json) 中的 `codex-cli-mcp` 条目合并到客户端的 `mcpServers` 下。保留已有的其他服务，重载 MCP 配置后检查工具列表。将示例中的脚本路径替换为实际绝对路径。如果客户端的 PATH 中找不到 `node`，请将 `command` 改为 Node.js 可执行文件的绝对路径。

```json
{
  "mcpServers": {
    "codex-cli-mcp": {
      "command": "node",
      "args": [
        "C:/Projects/codex-cli-mcp/dist/index.js"
      ],
      "env": {
        "CODEX_TASK_TIMEOUT_SECONDS": "0"
      }
    }
  }
}
```

Windows 上按 `CODEX_BIN`、当前用户独立安装的 `%LOCALAPPDATA%\Programs\OpenAI\Codex\bin\codex.exe`、PATH 中的 `codex.exe`、npm 启动脚本的顺序查找。安装了多个版本时，可用 `CODEX_BIN` 指定所需的 CLI 绝对路径。升级后可用 `--version` 复核。

若指定 `.cmd` 或 `.ps1`，服务只查找相邻的官方 npm 包原生程序或通过当前 Node 运行其 `bin/codex.js`。无法安全解析时启动失败。服务不拼接 shell 命令，不接收客户端传来的任意 CLI 参数。

### CLI 能力检测

从 v1.1.0 起，每个 MCP 进程在启动时并行执行一次 `codex --version`、`codex exec --help` 及 `codex exec resume|fork|review --help` 对应的三条帮助命令。检测只读取本地输出，不提交提示词，不调用模型，也不占用任务名额。MCP 初始化和工具列表无需等待检测。首次执行或查询总览会等待同一批结果，每条探测限时 2.5 秒，之后使用进程内缓存。升级 CLI 或更改 `CODEX_BIN` 后，请重启对应 MCP 服务以重新检测。

调用 `codex_task_status`，参数传 `{}`，即可查看 `cli.version` 和 `cli.commands`。带 `task_id` 的查询仍只返回任务信息。六个工具始终保留。

| 返回字段 | 如何判断 |
| --- | --- |
| `cli.version` | 实际启动的 CLI 版本，无法识别时为 `null`。 |
| `cli.commands.exec.available` | `true` 表示识别到该命令的帮助，`false` 表示明确缺少该命令，`null` 表示暂时无法判断。也可查询 `resume`、`fork`、`review`。 |
| `cli.commands.exec.options` | 帮助中识别到的相关 CLI 开关。不同子命令单独检测。可用参数仍以各 MCP 工具的输入格式为准。 |

例如，旧版缺少 `--worktree` 时，普通执行仍可用，只有要求工作树的调用返回 `CLI_UNSUPPORTED`。服务会使用等价的长短参数别名，不会静默移除沙箱、临时会话或子代理等设置。明确缺少所需开关时，服务在启动任务前返回错误，不创建任务日志，不计入限流或熔断。

帮助超时、输出格式无法识别或探测意外失败时，服务原样传入请求所需的开关，由 CLI 最终判断。检测无法保证具体模型、推理档位、账号权限或 JSONL 格式兼容。Windows x64 上已核对 `0.180.0` 与 `0.180.0-alpha.5.1` 的命令和开关，未设最低版本号。

## Codex CLI MCP Console

从 v1.2.0 起，Windows 发布包中的 `monitor\CodexCliMcpConsole.exe` 取代了 `monitor\CodexMonitor.exe`。[从源码构建](#从源码构建监控面板)的程序位于 `monitor\console\CodexCliMcpConsole.exe`。两个版本共用单实例锁。退出控制台不影响 MCP 服务或正在执行的任务。

升级时请等运行中的任务结束，再将各客户端的入口指向新版 `dist/index.js`，依次重启所有 MCP 实例。旧进程仍能上报任务，但不能加载新设置，也不识别新日志摘要。请避免新旧进程长期共用日志目录。控制台和 MCP 服务可以按任意顺序启动。

### 调整运行配置

1. 点击左下角「运行配置」，或按 `Ctrl+,`。可拖动滑块选择 1 至 12 并发，也可以直接输入整数。另可调整每小时启动次数、单任务超时（秒，0 为不限）、返回文本长度、连续失败阈值和熔断冷却时间（秒）。
2. 选择「保存并应用」或按 `Ctrl+S`。控制台仅保存自定义项，每个新版 MCP 实例约每秒读取一次。顶部显示同步状态，悬停可查看各实例的 PID 和状态。**限制按实例分别计算**，例如两个实例各设 2 并发，合计最多可运行 4 个任务。左侧的任务筛选不影响应用范围。
3. 点击单项的「自定义」可恢复跟随该实例启动时的值，或选择「全部跟随实例」，再保存。保存前可撤销修改。离线时未设置的字段仅显示参考值。多个实例的启动值不同时，界面显示「各自」。

降低并发不取消已有任务，低于新上限后才能继续接单。近一小时的启动记录、连续失败计数和已触发的熔断倒计时都会保留。超时和返回文本长度只影响新任务。

设置保存在 `%LOCALAPPDATA%\CodexCliMcp\console-limits.json`，退出控制台后仍生效，不修改客户端的 MCP 配置。优先级从高到低为自定义项、各 MCP 进程启动时的环境变量、内置默认值。删除此文件会恢复跟随各实例。文件无效时，已运行的实例沿用上次有效配置，新启动的实例使用启动值。若编辑过程中有外部修改，保存会停止，选择「重新读取」将舍弃草稿。使用自定义目录或客户端未传递 `LOCALAPPDATA` 时，给控制台和相关实例指定同一个用户私有的本地绝对路径 `CODEX_MONITOR_DIR`。

### 任务与监控

![模拟客户端的任务和实例 PID](./monitor/preview.png)

### 调用来源与 PID

实时任务、历史记录和日志详情同时显示调用客户端和 MCP 服务进程的 PID。同一客户端可启动多个进程，左侧选择单个实例时按实例区分。历史和用量页选择同一个来源时会合并该来源的各个 PID。来源仅供显示和筛选，不用作权限或身份校验。

1. 默认读取 MCP 初始化握手中的 `clientInfo.name`，其次尝试 `title`。仅保留能识别的名称，如 Antigravity、Claude Code、Gemini CLI、Cursor、VS Code、Windsurf、Cline、Roo Code 等。客户端自行报告名称，代理可能隐藏真实来源。
2. 名称缺失或无法识别时，Windows 控制台在连接时核对本地管道的实际 PID，再从该实例的直接父进程识别部分桌面客户端。此过程不读取命令行，不保存程序路径。控制台未在实例存活期间连接时，无法事后使用这个方法。
3. 仍无法识别的任务和缺少来源的旧记录显示「未知来源」。不会根据历史 PID 或项目目录猜测。可在特定客户端的 MCP `env` 中添加 `"CODEX_MCP_CLIENT_NAME": "工作区 A"` 并重启该服务。有效的手动名称优先于自动识别。名称会写入本地摘要，请勿填入密钥或个人信息。

### 实时任务

- **套餐和额度**。顶部显示本地记录里的套餐、各窗口剩余百分比、重置倒计时和记录时间。悬停查看具体重置时间。按窗口时长识别 5 小时、周额度或其他窗口，不根据套餐推测限制。例如 `prolite` 显示为 PRO LITE，仅上报周窗口时只显示一条进度条。新记录上报两个窗口时自动改为两条。窗口已过重置时间但没有新记录时显示「等待更新」。
- **单任务 Token**。任务行显示本轮 Token，日志详情列出输入、缓存命中、未缓存输入、输出和推理明细。同一轮内的多次模型调用会分别计入上下文。输入已经包含缓存命中，输出已经包含推理。未缓存输入等于输入减去缓存命中。未报告的数字显示「—」，报告为零的数字显示 0。不会将账户额度变化分摊给任务。
- **查看任务**。面板汇总当前 Windows 用户下接入的所有本项目 MCP 进程。按状态或左侧的实例 PID 筛选，用 `Ctrl+K` 搜索任务、目录、来源、任务 ID、会话 ID 或 PID。运行中的任务排在最前。并发占用和一小时启动次数按所选实例汇总，各进程仍独立限流。
- **打开会话**。点击任务标题或「会话」通过 `codex://threads/<session_id>` 唤起 Codex 客户端。需要客户端已关联该协议，并能访问该 CLI 保存的本地会话。临时任务或尚无 ID 的任务无法跳转，点标题可直接查看日志。
- **模型和权限**。任务行显示模型、Effort 和文件访问权限，支持按这些字段搜索。日志窗口同时显示网络限制与审批策略。标有「会话记录」时，数值取自本轮的 `turn_context`。面板在后台按会话 ID 和任务时间匹配本地 `CODEX_HOME/sessions` 下的记录（默认 `~/.codex/sessions`）。使用自定义 `CODEX_HOME` 时，面板和 CLI 应使用相同的本地路径。
- 临时任务或尚未匹配记录时显示「启动参数」，表示 MCP 传给 CLI 的值。未确认的字段显示「未报告」或短横线。审批策略和文件访问权限各自独立，例如「不请求审批」不代表「完全访问」。面板不会更改权限。
- **查看日志**。点击「日志」查看执行动态、最终答复、原始 JSONL 或错误输出。窗口支持跟随末尾、复制和打开日志目录。每个文件最多预览末尾 192 KiB，完整内容保留在任务日志目录，按服务的保留期限清理。
- **取消任务**。点击红色停止图标，确认任务标题、项目和 PID 后取消。面板仅向任务所属实例请求取消，由该实例终止对应的 CLI 进程树。已经写入的文件会保留。
- **驻留托盘**。关闭主窗口可隐藏到托盘，单击托盘图标或再次启动程序可恢复。右键可打开「运行配置」或「退出控制台」。用 `CodexCliMcpConsole.exe --tray` 可启动到托盘，`CodexCliMcpConsole.exe --settings` 可直接打开配置页。默认不注册开机启动项。

每个在线实例提供全部运行中任务和最近 50 个已结束任务。实例断开时面板在内存中合计保留最多 50 条断开前的任务，未确认结束的任务显示「已断开」。重新打开面板后，在线服务会重新上报数据。面板不会扫描其他 MCP 服务或独立 CLI 进程。

### 历史记录与用量统计

在侧栏或托盘菜单打开「历史记录」和「用量统计」，也可分别用 `CodexCliMcpConsole.exe --history`、`CodexCliMcpConsole.exe --usage` 唤起。两个页面汇总本机所有已接入的 MCP 实例，可分别通过「全部来源」下拉框按客户端筛选。两个页面的选择相互独立，不受实时页的 PID 筛选影响。打开这两个页面不会向模型或额度服务器发起请求。

**历史记录**按任务开始时间倒序排列。支持按来源、状态、日期筛选，用 `Ctrl+K` 搜索标题、目录、来源、PID、模型、任务或会话 ID。点击会话可在 Codex 客户端查看，原始日志已清理时日志按钮会禁用。断线导致最终状态不明的任务显示「未知」，重连后仍在运行的任务会从历史中撤回。历史页不能取消任务。

![按来源查看历史任务，使用模拟数据](./monitor/history-preview.png)

- 控制台将任务摘要按任务 ID 去重，保存在配置目录的 `task-history-v1.jsonl`。默认保留最近 90 个本地自然日，最多 10,000 条或 32 MiB，以先达到的限制为准。摘要包含标题（可能是提示词首行，最长 120 个 UTF-16 码元）、路径、来源、PID、ID、状态、模型、时间和用量等信息。不会把原始会话或回答全文复制到索引。索引的保留期独立于日志。
- 新版 MCP 在任务日志目录额外写入 `task.json`，随原有日志一起清理。控制台启动、进入相关页面和运行期间约每 30 秒检查一次日志，补入离线期间的记录。若使用自定义 `CODEX_LOG_DIR`，请给控制台指定与服务相同的本地路径。首次导入前已删除的日志无法补回。旧版日志若缺少任务类型，则不区分执行、续接或分叉。只在可确认本轮时回填 Token，缺失值显示「—」。

**用量统计**按本地时间选择今天、近 7 天或近 30 天。今天按小时汇总，其余按日期。悬停图表查看明细，环形图可切换模型和调用方式。总量、平均值、项目排行与分布只计有本轮总量的任务，成功率按完成数除以完成数与失败数之和计算。缓存命中率用同时上报输入和缓存的任务计算，星号表示该字段只覆盖部分任务。输入已包含缓存，输出已包含推理。 来源筛选会同步更新任务数、成功率、Token 明细、趋势、项目排行与分布。账户额度曲线始终展示整个账户，不随调用来源筛选。

![筛选 Antigravity 后的用量统计，使用模拟数据](./monitor/usage-preview.png)

**账户额度曲线**显示本机记录到的账户剩余额度，可能包含其他客户端的使用量。可选择实际出现的 5 小时、周或其他窗口。在近 30 天视图中，不足一天的窗口按日显示实际采样的最低与最高剩余值，悬停可查采样时间。重置、套餐变化或长时间无记录时曲线断开，不按 Token 推算额度，不把账户变化分配给任务。同一 `CODEX_HOME` 混用账号时无法按账号拆分。仅在用量页可见时分批扫描最近的会话文件，每 15 秒检查增量。配置目录的 `quota-series-v1.json` 缓存近 30 天最多 48,000 条快照、文件标识和读取位置。首次加载期间数据会逐步补齐，未打开用量页也不影响任务归档。

如需清理本地索引，可退出控制台后移除上述两个索引文件。下次打开时，仍存在的日志和会话记录会重新导入。请将配置目录和日志目录放在个人私有的本地磁盘上。

### 本地用量数据来源

额度栏显示的是最近一次本地记录。打开面板时立即检查，显示期间每 10 秒检查一次，隐藏到托盘后暂停额度读取。面板从本地会话目录中最近修改的 48 个 `rollout-*.jsonl` 文件末尾查找 `event_msg` 中的 `token_count.rate_limits`，每个文件最多读取末尾 2 MiB，未变化的文件复用内存缓存。按事件时间选择最新通用 Codex 记录，忽略独立功能的额度。没有新记录时，其他设备的使用量、切换账号或更换套餐可能尚未反映出来。同一目录混用多个账号时，显示的是最新记录所属的账号，面板不会读取登录凭证来判断当前身份。

面板按任务时间、会话 ID 和轮次 ID 匹配本地 `token_usage_record`，取最新的 `turn_token_usage`。续接或分叉时，只采用匹配到的本轮记录。没有记录时显示「—」。原始 `turn.completed.usage` 和 MCP 返回的 `stats` 在续接时可能包含整个会话的历史用量。新建会话可直接使用 CLI 的最终统计，旧服务缺少明细时面板也会从任务的 `stdout.jsonl` 末尾读取。临时任务通常要等任务结束后才有计数，失败或取消的任务可能只有部分记录。 避免多个实例同时续接同一会话。若在任务时间范围内匹配到多个轮次，续接或分叉的 Token 会显示「—」，并从 Token 合计中排除。

面板通过限制为当前用户的 Windows 命名管道通信。管道名和单实例锁放在 `%LOCALAPPDATA%\CodexCliMcp`。元数据包括任务标题（提示词首行或审查标题，最长 120 个 UTF-16 码元）、目录、状态、计数及 ID。额度和 Token 统计仅在本地读取，不调用远程接口，不发起额外模型请求。使用自定义通信目录时，请将双方的 `CODEX_MONITOR_DIR` 指向同一用户私有的本地目录。

### 从源码构建监控面板

使用 Qt 6 Widgets、Network、Svg，测试另需 Qt Test。本机使用 Qt 6.12.1 MinGW 64 位、MinGW 15.1、CMake 和 Ninja。先在项目根目录运行 `npm ci` 安装 Node 依赖。部署前从托盘退出原有面板，已有 MCP 任务可继续运行。

```powershell
npm run monitor:build -- -Test
# 仅运行界面测试，不替换发布目录
npm run monitor:test
# 自定义工具链位置
.\monitor\build.ps1 -QtRoot 'C:\Qt\6.12.1\mingw_64' -ToolsRoot 'C:\Qt\Tools' -MinGW 'mingw1510_64' -Test
```

构建脚本编译 TypeScript 和 C++，并用 `windeployqt` 将依赖放在 `monitor\console`，保留原有 `monitor\release` 目录。移动应用时请保留整个目录。Qt 测试在独立临时目录内启动实际 stdio 入口和两个使用模拟 CLI 的 MCP 实例，覆盖配置保存和恢复、多实例热更新、文件冲突、调用来源识别、历史归档与恢复、按来源筛选、用量统计和额度曲线、跳转链接、日志、托盘、单实例唤起、重连、取消与子进程清理。常规测试会拦截跳转链接，不会切换桌面会话或消耗模型额度。

## 使用

四个执行工具都要求传入 `cwd`，建议使用绝对路径。可选 `model`、`effort`（`low`、`medium`、`high`、`xhigh`）和 `wait_seconds`。执行工具默认等 30 秒，支持 0 到 120 秒。设成 0 会立即返回任务编号。调用等待结束时任务可能仍在后台运行，使用同一服务器实例的 `codex_task_status` 获取后续结果。

**单个任务默认不限时。** 省略 `CODEX_TASK_TIMEOUT_SECONDS` 或将它设为 `"0"`，服务就不会按运行时长终止任务。`wait_seconds` 只控制本次调用等多久。后台任务会持续占用并发槽位，直到任务结束、手动取消或客户端断开。若旧配置中已有正数时限，需删除该项或改为 `"0"`，然后重启对应的 MCP 服务。

| 工具 | 行为与参数 |
| --- | --- |
| `codex_exec` | 新会话。必填 `prompt`。`sandbox` 默认 `workspace-write`，也可设为 `read-only`。`subagents` 可选，省略时沿用 CLI 设置。`worktree`、`ephemeral`、`skip_git_repo_check` 默认关闭。 |
| `codex_resume` | 在已保存会话中续接。必填 `session_id` 和 `prompt`，可选 `skip_git_repo_check`。 |
| `codex_fork` | 从已保存会话继承历史并分配新 ID。必填 `session_id` 和 `prompt`，可选 `worktree`、`skip_git_repo_check`。 |
| `codex_review` | 使用 `codex exec review --json -o`。`prompt`、`uncommitted: true`、`base`、`commit` 最多选一个。省略目标时审查未提交变更。可传 `title`。 |
| `codex_task_status` | 传 `task_id` 获取单个任务，`wait_seconds` 默认为 0，最长 120 秒。省略 ID 列出 CLI 能力、运行中及最近 50 个已结束任务、空闲槽位、近一小时启动次数和熔断状态。 |
| `codex_task_cancel` | 必填 `task_id`。终止该任务的进程树并等待清理。重复取消已结束任务会得到原结果，不回滚文件。 |

### 一次只读调用

向 `codex_exec` 传入以下参数，替换项目路径即可。这个例子允许在未初始化 Git 的目录内运行。

```json
{
  "cwd": "C:/Projects/codex-cli-mcp",
  "prompt": "只阅读 package.json，概括可用的 npm 脚本。",
  "sandbox": "read-only",
  "ephemeral": true,
  "skip_git_repo_check": true,
  "wait_seconds": 0
}
```

如果收到 `running`，保留返回的 `task_id`。用 `codex_task_status` 等待，避免重复发起同一任务。客户端单次调用超时应大于请求的 `wait_seconds`。

若客户端在首次调用等待期间发送 MCP 取消通知，服务会停止该任务。需要后台执行时建议使用 `wait_seconds: 0`。拿到任务编号后，取消状态查询只会结束本次等待，停止任务请用 `codex_task_cancel`。

```json
{ "task_id": "<上一步的 task_id>", "wait_seconds": 30 }
```

### 会话和 Worktree

- `task_id` 由本服务生成，作用域是当前进程。`session_id` 来源于 CLI 的 `thread.started.thread_id`，事件到达前可为 `null`。续接和分叉仅接受会话 UUID。同一实例会占用运行任务的源会话及已知新会话，冲突返回 `SESSION_BUSY`。
- `ephemeral: true` 仍会产生会话 ID，但 CLI 不保存可供后续恢复或分叉的会话文件。它与 `worktree: true` 互斥。MCP 仍会按日志策略保存执行记录。控制台的历史索引会独立保留任务摘要，最长 90 个自然日。标题可能包含完整的短提示词。
- `resume` 和 `fork` 用子进程的 `cwd` 设置目录，保留 CLI 原生会话配置。两者不接受新会话的 `sandbox` 和 `subagents` 参数。需要从干净上下文开始时使用 `codex_exec`。
- `worktree: true` 要求 Git 仓库已有提交。服务将 CLI 的会话 ID 与 Git 工作树管理目录的 `codex-thread.json` 中的 `ownerThreadId` 匹配，并校验反向链接。结果包含 `worktree_path`、`branch`、`base_commit`、`changed_files`。分离头状态下 `branch` 为 `null`。若版本变化导致无法确认归属，会提供 `metadata_warning`，不会猜测最近创建的工作树。
- 服务不会自动合并或删除工作树。可运行 `git -C "<worktree_path>" status --short` 检查未跟踪文件，再用 `git -C "<worktree_path>" diff <base_commit>` 查看已跟踪文件差异。对同一仓库并行写入时，建议每个任务使用独立工作树。

## 配置

数字环境变量中仅 `CODEX_TASK_TIMEOUT_SECONDS` 允许为 0，其余均为正整数。修改环境变量后需重启对应 MCP 实例。通过本地控制台[调整运行配置](#调整运行配置)可热更新其中六项数值。

| 环境变量 | 默认值 | 作用 |
| --- | --- | --- |
| `CODEX_BIN` | 自动查找 | 官方 CLI 可执行文件的绝对路径 |
| `CODEX_MCP_CLIENT_NAME` | 自动识别 | 覆盖当前 MCP 实例的[调用来源](#调用来源与-pid)。最多 32 个 UTF-16 码元，以字母或汉字开头，可含数字和不相邻的空格、点、下划线、连字符。不合规、疑似密钥或保留名称会回退到自动识别。 |
| `CODEX_MONITOR_DIR` | `%LOCALAPPDATA%\CodexCliMcp` | 控制台和各 MCP 实例共享的本地目录，包含通信地址、配置和本地索引 |
| `CODEX_ALLOWED_ROOTS` | 不限制根目录 | 允许作为 `cwd` 的目录。Windows 用分号分隔绝对路径，例如 `C:\Projects;D:\Labs`。每个根目录都必须存在。服务用真实路径校验根目录及请求目录，拒绝指向外部的目录联接和符号链接。 |
| `CODEX_MAX_CONCURRENCY` | 3 | 同时执行的任务上限，超过即返回错误，无等待队列 |
| `CODEX_MAX_STARTS_PER_HOUR` | 60 | 滑动 60 分钟内可接纳的执行请求数 |
| `CODEX_CIRCUIT_BREAKER_THRESHOLD` | 5 | 连续执行失败次数，成功清零，取消不计失败 |
| `CODEX_CIRCUIT_BREAKER_COOLDOWN_SECONDS` | 300 | 熔断后暂停接纳新任务的秒数 |
| `CODEX_TASK_TIMEOUT_SECONDS` | 0 | 0 表示不限时。设为正整数时按秒限制任务总时长，超时终止进程树并返回 `TASK_TIMEOUT` |
| `CODEX_MAX_OUTPUT_CHARS` | 12000 | 最终答复长度上限，按 UTF-16 计数，避免切断代理对 |
| `CODEX_LOG_DIR` | `os.tmpdir()/codex-cli-mcp-logs` | 日志根目录，建议使用项目外的用户私有目录 |
| `CODEX_LOG_RETENTION_DAYS` | 7 | 完成日志保留天数，服务启动时及每 24 小时检查 |

并发、限流、熔断、会话互斥和任务表均为单进程内存状态。重启清空，多个客户端实例独立计数。启动次数不代表模型请求次数、子代理数量或订阅实际消耗。

## 结果、错误和日志

MCP 返回 `structuredContent`，同时提供等价的文本 JSON 以兼容纯文本客户端。读取任一份即可。状态为 `running`、`completed`、`failed` 或 `cancelled`。成功时查看 `final_message`，被截断时有 `truncated: true` 和 `hint`。`stats` 统计 JSONL 事件、已完成的命令和子代理工具步骤。CLI 提供用量时还包含 `input_tokens`、`cached_input_tokens`、`output_tokens`、`reasoning_output_tokens` 和 `total_tokens`，未知字段省略。解析器会跳过格式异常或超过 4 Mi 个 UTF-16 码元的单行，并计入 `skipped_lines`，原始流仍落盘。

`changed_files` 结合文件事件、执行前后的 Git 状态和提交差异，最多列出 100 条。已有未提交修改、同一目录的其他写入、大型仓库和工具未报告的改动可能使列表不完整。最终以 Git 和实际文件为准。

每个 `log_path` 指向独立任务目录，包含 `stdout.jsonl`、`stderr.log`、任务结束时写入的 `task.json` 以及 CLI 生成时的 `final.txt`。临时 `last.tmp` 在结束后改名。清理只处理带完成标记的任务目录中的已知日志文件。原始日志可能包含代码、命令及敏感输出，按需限制本地访问。服务自身的诊断只写 stderr。

失败时读取 `error.code`、`error.message`、`error.retryable`。能确定等待时间时提供 `error.retry_after_seconds`。CLI 错误最多附带 1200 个字符的 `error.stderr_tail`。

| 错误码 | 处理建议 |
| --- | --- |
| `CONCURRENCY_LIMIT`、`SESSION_BUSY`、`RATE_LIMIT`、`CIRCUIT_OPEN` | 先查询任务列表，根据建议的等待时间再试 |
| `INVALID_ARGUMENT`、`INVALID_CWD`、`CWD_NOT_ALLOWED` | 检查互斥参数、目录及白名单 |
| `SESSION_NOT_FOUND`、`TASK_NOT_FOUND` | 核对会话持久性、任务所属实例和最近 50 条的保留范围 |
| `AUTH_REQUIRED`、`UPSTREAM_LIMIT` | 在官方 CLI 检查登录或额度，避免反复提交 |
| `CLI_UNSUPPORTED` | 查看错误中的版本和缺失项，按需调整可选参数或升级 CLI，随后重启 MCP 服务。不要自动放宽访问权限。 |
| `CLI_ARGUMENT` | CLI 实际拒绝了所传参数，请检查该子命令支持的参数、取值及组合。 |
| `TASK_TIMEOUT`、`CLI_FAILED`、`NO_RESULT`、`SPAWN_FAILED`、`LOG_ERROR` | 查看本地日志和已有改动，再决定后续操作 |

## 运行边界与验证

- CLI 自行处理官方登录。服务不访问认证文件，不向子进程传入宿主 API 密钥和桌面 IPC 变量。子进程环境只保留必要系统项及 `CODEX_HOME`，设置 `CODEX_CLI_MCP_CHILD=1`。带此标记重新启动本服务会被拒绝。不要把这个委派服务注册为 Codex 自己的工具。
- 根目录白名单校验传入的 `cwd`。CLI 原生托管工作树可以位于源仓库外。若要将返回的工作树路径用于下一次 `cwd`，需确保该路径也在允许范围内。文件访问仍取决于 Codex 沙箱及已有会话权限。仅向可信的本地客户端开放此服务。
- 客户端关闭 stdin、可捕获的退出信号、取消和执行超时都会触发清理。Windows 使用 `taskkill /PID <pid> /T /F`。强制结束服务自身、系统崩溃或断电时无法保证执行退出回调。需要保留后台任务时保持同一 stdio 连接。
- `npm test` 会编译并运行 Node 内置测试，采用模拟 CLI 和临时 Git 仓库，不消耗模型额度。
- `npm run smoke` 会编译并通过官方 SDK 客户端启动 `dist/index.js`，实际发起三次只读临时调用，会使用 Codex 额度。测试验证工具列表、UTF-8 答复、日志、状态、取消与断开。Windows 通过 CIM 快照对照 PID、父进程和创建时间，确认正在等待的 PowerShell 与 Codex 进程树均已退出。成功时清理本次测试目录，失败时打印保留路径。
