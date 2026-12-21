# VCMI AI Lord 技术说明

本文面向想理解实现、修改源码或排查问题的人。  
玩家向介绍、截图和快速上手见项目根目录的 [README.md](../README.md)。

## 1. 架构

```text
VCMI_client / VCMI_server
        │
        │  MCP over localhost:8787
        ▼
agent/src/server.mjs
        │
        ├── LangGraph（ lord-graph.mjs ）
        ├── LordSession（ session.mjs ）
        ├── 策略库/记忆（ knowledge.mjs / memory.mjs ）
        └── LlmClient（ llm.mjs ）
                    │
                    ▼
            OpenAI-compatible /chat/completions
```

AI Lord 是战略层；VCMI 原有的 C++ 执行器负责寻路、移动、战斗和规则。  
“AI Lord”是玩法概念；代码和技术文档中连接的外部模型服务称为 LLM。

## 2. C++ 侧

主要文件：

```text
vcmi-1.7.5/AI/Nullkiller2/LlmLord/
  LlmLordController.cpp/.h     计划和回合状态、调用预算、日志
  LlmStateExporter.cpp/.h      导出可见状态快照
  LlmTaskSchema.cpp/.h         任务/选项解析和校验
  LlmLordGuard.cpp/.h          计划合法性守卫
  LlmMcpClient.cpp/.h          连接本地 MCP agent
```

执行入口：

```text
vcmi-1.7.5/AI/Nullkiller2/Engine/Nullkiller.cpp
  executeLlmTask()
```

任务最终映射到原版行为：

```text
CaptureObjectsBehavior
ExplorationBehavior
RecruitHeroBehavior
GatherArmyBehavior
DefenceBehavior
ExecuteHeroChain
...
```

此外改动的引擎部分：

- `lib/VCMIDirs.cpp`：读取本地 Heroes III 数据目录；
- `lib/StartInfo.h`、`lib/networkPacks/SaveLocalState.h`、`lib/callback/CCallback.*`、`server/NetPacksServer.cpp`：保存/恢复 AI Lord 状态；
- `client/CPlayerInterface.cpp`、`client/lobby/CSavingScreen.cpp`：自动/手动存档目录；
- `server/battles/BattleProcessor.cpp`：人类战斗前额外留档；
- `client/adventureMap/AdventureMapInterface.cpp`：ESC 退出确认；
- `server/CGameHandler.cpp`：服务端消息时间戳；
- `config/schemas/settings.json`：控制台日志格式；
- `Mods/vcmi/Content/config/translations/chinese.json`：中文选项文案。

## 3. agent 侧

```text
agent/src/server.mjs       MCP 服务、工具入口
agent/src/lord-graph.mjs   LangGraph 规划/反思流程
agent/src/session.mjs      会话、预算、校验
agent/src/llm.mjs          provider 配置、HTTP 调用、上下文裁剪
agent/src/knowledge.mjs    公理和策略建议检索
agent/src/council.mjs      议事/多角色讨论
agent/src/run_agent_logged.mjs  带日志包装的启动入口
```

MCP 工具：

```text
plan_turn
replan_after_stop
report_result
status
```

## 4. 计划与预算

- 正常每回合规划调用上限为 2；
- 重要报告/重新规划不占普通预算；
- `planningAttempt` 用于在同一回合内正确重置有状态流程；
- 非法计划、坏 JSON、不支持的 provider 配置等属于致命错误；
- 普通任务失败、英雄战死、移动力不足等属于可记录的普通失败，不会悄悄切回原版 AI。

## 5. 模型配置

`agent/models.json` 的字段：

```text
active
providers[].id
providers[].name
providers[].baseUrl
providers[].apiKeyEnv
providers[].authHeader
providers[].model
providers[].reasoningEffort
providers[].thinkingMode
providers[].temperature
providers[].maxTokens
```

规则：

- `active` 必须指向一个存在的 provider；
- `id` 不能重复；
- `baseUrl`、`apiKeyEnv`、`model` 必填；
- 密钥只通过 `apiKeyEnv` 引用，不能写进配置文件；
- 推理等级由选中 provider 强制生效；游戏内 tier 只控制反思次数和状态裁剪；
- provider 缺失或密钥为空时，agent 启动失败并写入日志。

## 6. 任务 schema

AI Lord 可以给出的任务：

| 任务 | 作用 |
|---|---|
| `explore` | 探索目标区域 |
| `explore_and_gather` | 探索并顺路采集资源/访问目标 |
| `move_and_hold` | 移动到指定位置并保持 |
| `capture_mine` | 占领资源点 |
| `build_town` | 建造城镇建筑 |
| `recruit_creature` | 招募生物 |
| `retreat_to_town` | 撤退到城镇 |
| `visit_object` | 访问地图对象 |
| `recruit_hero` | 招募英雄，支持优先级选项 |
| `teach_spell` | 英雄教法术 |
| `learn_spell` | 英雄学法术 |
| `transfer_scroll` | 转移卷轴 |
| `defend_town` | 守城 |
| `gather_army` | 集结部队 |
| `upgrade_creatures` | 升级部队 |

任务可以带 `options`，例如探索时是否允许战斗、招募英雄时的多个候选条件。执行器会按顺序尝试，直到找到合法且可执行的那一项。

## 7. 策略库

```text
agent/knowledge/axioms.json
agent/knowledge/strategy-pack.json
```

每次规划会根据当前状态推导场景标签，例如：

```text
early-game
hero-recruit
main-hero
main-hero-lost
economy
defence
```

策略建议只供参考，AI Lord 可以忽略它，尤其是金币要用于更紧急目标时。

## 8. 日志

```text
userdata/llm-logs/<gameId>/<player>/turn-XXXX.jsonl
userdata/logs/vcmilord-agent.log
userdata/logs/VCMI_Client_log.txt
```

日志包括：

- 提示词和最终用户消息；
- 模型原始返回；
- 任务计划、校验结果、失败原因；
- 每次调用使用的 provider/model/reasoning 配置；
- 重要事件和重新规划原因。

环境变量：

```text
VCMILORD_LOG_CONSOLE=1
VCMILORD_LOG_FILE=1
VCMILORD_HOST=127.0.0.1
VCMILORD_PORT=8787
VCMILORD_MEMORY=1
```

## 9. 存档

- 自动存档：按游戏/地图模板分目录，按日期保存，不覆盖旧日期；
- 根目录 `Saves/AUTOSAVE.vsgm1`：最新自动存档；
- 根目录 `Saves/BATTLE.vsgm1`：只在对人类玩家的战斗前保存；
- 手动存档：同一局目录，`manual_` 前缀；
- 具体实现位于 `client/CPlayerInterface.cpp`、`client/lobby/CSavingScreen.cpp`、`server/battles/BattleProcessor.cpp`。

## 10. Heroes III 数据目录

`heroes3_path.txt` 写一行 Heroes III 根目录或 `Data` 目录。`启动游戏.bat` 读取后设置环境变量 `VCMI_HEROES3_PATH`；`VCMIDirsWIN32::dataPaths()` 读取该变量（也兼容 `dirs.json` 中的 `heroes3DataPath`），把对应目录加入初始 data paths。用户不需要复制游戏数据，也不需要创建 junction。

## 11. 构建

本项目按“完整 VCMI 源码 + 改造”发布，使用者需要自己编译。界面开关、存档和 AI 状态改动涉及 `lib/`、`client/`、`server/` 和 `AI/` 多处，不能只替换几个 DLL。

构建环境：

- MSYS2 / UCRT64；
- CMake 和 Ninja；
- VCMI 自带依赖（Conan 或系统包，详见 `vcmi-1.7.5/docs/developers/Building_Windows.md`）。

当前开发机上的 `tools/build.sh` 是本地构建包装脚本，会并行构建并写入 `tools/build.log`。源码使用者应按 VCMI 官方 Windows 构建文档配置环境，并让输出位于 `vcmi-1.7.5/build/bin`，这样 `启动游戏.bat` 才能找到运行时。

当前 Windows 构建关闭了 Qt launcher，游戏通过 `启动游戏.bat` 启动；数据目录由 `heroes3_path.txt` 指定。

Agent 依赖安装：

```bash
cd agent
npm install
```

然后在 `agent/.env` 中配置所选 provider 的密钥，运行 `启动游戏.bat`。

## 12. 已知限制

- 只验证了 Windows + VCMI 1.7.5 环境；
- 需要外部 LLM API，会有费用和延迟；
- 需要额外启动 Node.js agent；
- 当前不提供图形化数据目录选择界面；
- 计划质量受模型能力和 API 服务质量影响；
- 游戏本体素材仍需用户自己提供；
- 本项目是 VCMI 的非官方版本，不包含 Heroes III 原版游戏数据或 ISO。
