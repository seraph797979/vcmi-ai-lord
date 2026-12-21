# VCMI AI Lord

这是一个基于 VCMI 1.7.5 的非官方分支。它在原版 AI 之外加入了一位 **AI Lord（AI 领主）**：由 AI Lord 决定战略目标、主英雄和每个英雄的行动顺序，VCMI 原有的 C++ 执行器负责寻路、移动、战斗和规则。

> 非官方项目，不代表 VCMI Team。  
> 基于 VCMI 1.7.5。  
> 实现细节、协议、配置和构建见 [技术文档](docs/TECHNICAL.md)。

---

**##智能提升，更贴近人类玩家**

### 你的对手会应用策略库中人类玩家的经验，制定战略目标

AI Lord 每回合都会重新看局势：谁是主英雄，这回合要扩张、要防守，还是先攒兵；哪个英雄去探路，哪个英雄回城，哪个英雄去占矿。它把这些安排成有先后的任务，再交给 VCMI 执行。

同一个地图，换一个局势，它的目标顺序也会变。你会遇到一个会判断“这回合该干什么”的对手。

### 策略来自人类玩家的经验

AI Lord 会用我们整理的人类玩家经验策略库。库里收录的是玩家在实战里总结出来的思路，AI Lord 每回合根据当前局面查找相关建议，再自己决定要不要采纳。

它不会照着一条固定脚本走到底。当前金币该留给城镇、兵力还是英雄，敌人在哪、主英雄状态如何，都会影响它最后的决定。

### 有主英雄，也有全局安排

AI Lord 会认定一位主英雄，并围绕他安排整回合的行动：主力去清怪、占关键点，副英雄去探路、捡资源、守城或传兵。

它也会处理英雄和城镇的日常事务：建设、招兵、招募英雄、学法术、教法术、转移卷轴、集结部队、升级部队、守城和撤退。

### 不用替 AI 微操

AI Lord 只给战略任务：哪个英雄、做什么、去哪里、什么时候停。真正的寻路、移动、战斗、资源结算和规则检查由 VCMI 原有的 C++ 执行器完成。

你看到的是合法的行军和战斗，不用替它一格格点地图，也不用担心它突然瞬移或者乱改兵。

### 存档更省心

自动存档按天保留，不会把前一天的自动存档覆盖掉；涉及你的战斗前会额外留档；手动存档和自动存档放在同一局的目录里。想回看某一天的局面，不用在一堆同名文件里找。

---





## 领主模式选项说明

<img width="2240" height="1788" alt="VCMI_client_tj9BihVJkY" src="https://github.com/user-attachments/assets/6fbd0b66-6e82-4d27-ba6a-31cee70ab2b6" />


领主模式在开局设置里。

### 领主开关

| 选项             | 说明                                                                        |
| -------------- | ------------------------------------------------------------------------- |
| **启用 AI 领主**   | 总开关。关闭时电脑完全按原版 AI 行动；开启后由 AI Lord 负责战略决策，VCMI 负责执行。如果 AI 起始资源高于你，难度会明显上升。 |
| **发现人类玩家后接管**  | 电脑先按原版 AI 发展；当它的视野里第一次出现你的英雄或城镇时，AI Lord 开始接管。                            |
| **开局即由 AI 接管** | 第一天就由 AI Lord 接管，不经过原版 AI 阶段。前期压力更大。                                      |

“发现人类玩家后接管”和“开局即由 AI 接管”二选一。

### 推理强度

| 选项                 | 说明                                               |
| ------------------ | ------------------------------------------------ |
| **无推理强度（默认）**      | 关闭隐藏思考过程，不产生 reasoning tokens，只返回最终计划。响应最快、消耗最少。 |
| **低推理强度**          | AI Lord 只做一次判断，不做反思复算。速度快、消耗低；复杂局面下决策质量一般。       |
| **中推理强度**          | 遇到关键节点（发现强敌、发现空城、路被堵死等）时做一轮反思复算，再给出决定。兼顾质量和消耗。   |
| **高推理强度（需自行编译开启）** | 允许更多轮反思复算，适合多英雄协同和时序判断。当前版本置灰不可选，需要自行修改源码并重新编译。  |

### 记忆与高级模式

| 选项          | 说明                                                                                           |
| ----------- | -------------------------------------------------------------------------------------------- |
| **跨对局经验记忆** | 开启后，每局会把得失提炼成经验存入本地库，下一局遇到相似局面时检索复用。经验只保存在本地硬盘，只存提炼后的结论，不保存整局原始日志。关闭时每局从白板开始；与推理强度互相独立。默认关闭。 |

以下模式当前在界面中置灰，需要自行修改源码并重新编译后才能使用：

| 选项                | 说明                                                                                                                                |
| ----------------- | --------------------------------------------------------------------------------------------------------------------------------- |
| **结盟模式（需自行编译开启）** | 允许电脑势力分组结盟：同队共享视野，对队外势力（包括人类玩家）共同作战。关闭时全体互为敌人，组队设置不可用。开启时可以设置组队数量，人类也能被编入某个队伍与 AI 结盟。该模式下建议人类与部分 AI 结盟，否则多家电脑联手时兵力和情报优势叠加，难度会非常高。 |
| **势力议会（需自行编译开启）** | 结盟后，同一盟约内的各方领主先开会协商整体作战计划，再各自回本势力给英雄下达任务。需要先开启结盟模式；可以和领主议会叠加，叠加时先开跨势力会议，再开本势力会议。模型调用量会显著增加。                                       |
| **领主议会（需自行编译开启）** | 本势力内，AI Lord 先与麾下每个英雄开会协商：英雄提出方案、互相质疑，AI Lord 仲裁后统一下达任务。可以和势力议会叠加。模型调用量会显著增加。                                                     |
| **议会频率（周一至周日）**   | 两个议会各自有一组星期复选框，勾选哪些天就只在哪些天召开。默认只勾选周日。当前置灰不可选。                                                                                     |

> 议会类模式的算力消耗很高，原开发者没有额外成本测试，需要有兴趣的开发者自行修改开关并重新编译后使用。

## 运行准备

### 需要什么

- Windows 10/11 64 位；
- 一份合法的 Heroes III 游戏数据（`Data`、`Maps`、`Mp3` 等）；
- 编译后的 VCMI 运行时；
- Node.js 22 或更新版本，用于启动本地 AI 服务；
- 一个可用的模型 API 地址和密钥。

仓库不包含 Heroes III 原版游戏数据，也不包含 ISO。源码发布包不包含 `build` 产物和 `agent/node_modules`，第一次使用需要先编译并安装 agent 依赖。

### 指定 Heroes III 数据目录

编辑项目根目录的：

```text
heroes3_path.txt
```

文件里写一行路径。推荐填 Heroes III 根目录，也就是包含 `Data`、`Maps`、`Mp3` 的目录：

```text
C:\Games\Heroes3
```

也可以直接填 `Data` 目录，程序会自动找到上一级：

```text
C:\Games\Heroes3\Data
```

支持 `#` 注释：

```text
# 我的 Heroes III 目录
C:\Games\Heroes3
```

然后运行 `启动游戏.bat`。脚本会读取这个路径并交给 VCMI，不需要把 Heroes III 文件复制进 `userdata`。

> 直接运行 `VCMI_client.exe` 时不会读取这个配置，请用 `启动游戏.bat`。

### 配置模型服务

编辑：

```text
agent/models.json
```

`active` 选择当前使用的模型服务。实际密钥放在 `agent/.env` 或系统环境变量里，`models.json` 只写环境变量名。多个服务商可以同时列在 `providers` 里，切换时改 `active` 即可。

最小配置和完整字段说明见 [技术文档](docs/TECHNICAL.md)。

### 启动

```text
启动游戏.bat
```

脚本会检查运行时、同步配置和 VCMI 自带 Mod、读取 `heroes3_path.txt`，并在 AI 服务没有运行时启动它，最后启动 VCMI 客户端。

AI 服务日志：

```text
userdata/logs/vcmilord-agent.log
```

---

## ---

## 当前限制

- 只验证了 Windows + VCMI 1.7.5 环境；
- 需要外部模型 API，会产生费用和延迟；
- 需要额外运行 Node.js AI 服务；
- 当前没有图形化的 Heroes III 目录选择界面，使用 `heroes3_path.txt`；
- AI Lord 的计划质量受模型能力和 API 服务质量影响；
- 游戏数据需要玩家自己准备；
- 本项目是 VCMI 的非官方版本，不包含 Heroes III 原版游戏数据或 ISO。

---

## 来源与许可

本项目是 VCMI 的修改版分支，基于 VCMI 1.7.5。

- VCMI 源码：GPL-2.0-or-later，见 `license.txt`；
- VCMI 自带素材（`Mods/vcmi`）：CC-BY-SA 4.0；
- Heroes III 原版游戏数据：不包含在仓库中，用户需自行合法拥有；
- 本项目是**非官方**分支，不冒充 VCMI 官方；
- 保留 `VCMI` 名称仅用于说明来源和兼容目标。

上游项目：

```text
https://github.com/vcmi/vcmi
```

---

# VCMI AI Lord (English)

An unofficial fork based on VCMI 1.7.5. It adds an **AI Lord** on top of the original AI. The AI Lord sets the strategic goals, the main hero, and the order of each hero's actions. VCMI's original C++ executor still handles pathfinding, movement, combat, and rules.

> Unofficial project, not affiliated with or endorsed by the VCMI Team.  
> Based on VCMI 1.7.5.  
> See [docs/TECHNICAL.md](docs/TECHNICAL.md) for implementation details, protocol, configuration, and build notes. The technical document is currently written in Chinese.

## Smarter play, closer to a human opponent

### Your opponent uses human-player experience from the strategy library to set strategic goals

Every turn, the AI Lord looks at the situation again: who the main hero is, whether this turn is for expansion, defense, or building up an army, which hero scouts, which hero returns to town, and which hero takes a mine. It turns those choices into an ordered task list and hands it to VCMI to execute.

Change the situation on the same map, and the order of goals changes too. You face an opponent that decides what this turn is actually for.

### Strategy comes from human-player experience

The AI Lord uses a strategy library collected from human player experience. Each entry records an idea players developed in real games. Every turn the AI Lord looks up relevant advice for the current situation and decides whether to use it.

It does not follow a single fixed script from start to finish. Gold may be needed for a town, troops, or a hero; the enemy's position and the main hero's condition all affect the final decision.

### A main hero and a plan for the whole map

The AI Lord picks a main hero and plans the turn around that hero: the main force clears monsters and takes key points, while secondary heroes scout, collect resources, defend towns, or move troops.

It also handles daily hero and town work: construction, recruiting creatures, recruiting heroes, learning and teaching spells, transferring scrolls, gathering armies, upgrading creatures, defending towns, and retreating.

### No need to micromanage the AI

The AI Lord gives strategic tasks only: which hero, what to do, where to go, and when to stop. The real pathfinding, movement, combat, resource accounting, and rule checks are done by VCMI's original C++ executor.

You see legal marches and battles. You do not need to click the map tile by tile for the AI, and you do not need to worry about teleporting heroes or sudden illegal army changes.

### Save management

Autosaves are kept per day, so yesterday's autosave is not overwritten. A separate save is made before battles that involve you. Manual saves and autosaves stay in the same game folder. Looking back at a particular day no longer means searching through a pile of identical filenames.

## AI Lord mode options

The AI Lord mode is set in the pre-game options. Some UI text still says "大模型" (large model); this document calls it AI Lord.

<img width="2208" height="1776" alt="VCMI_client_YIb2FflLGQ" src="https://github.com/user-attachments/assets/aa8f6e83-33fb-4fdb-b90f-7fe9e2d5c0b0" />


### Lord switches

| Option | Description |
|---|---|
| **Enable AI Lord** | Master switch. When off, the computer plays with the original AI. When on, the AI Lord makes strategic decisions and VCMI executes them. The AI becomes better at moving troops together, planning across turns, and concentrating forces. If the AI starts with more resources than you, the difficulty rises noticeably. |
| **Take over after spotting a human player** | The computer starts with the original AI. When your hero or town first appears in its view, the AI Lord takes over. Once it has taken over, it does not fall back to the original AI if your units later leave its view. |
| **Take over from day 1** | The AI Lord takes over on day 1, with no original-AI phase. Early pressure is higher. |

Choose either "Take over after spotting a human player" or "Take over from day 1".

### Reasoning strength

| Option | Description |
|---|---|
| **No reasoning (default)** | Turns off hidden thinking, produces no reasoning tokens, and returns only the final plan. Fastest and cheapest. |
| **Low reasoning** | The AI Lord makes one judgment and does no reflection pass. Fast and cheap; weaker decisions in complex positions. |
| **Medium reasoning** | At key moments (a strong enemy appears, an empty town is found, the path is blocked, and so on), it runs one reflection pass before deciding. Balances quality and cost. |
| **High reasoning (source build only)** | Allows more reflection passes, useful for multi-hero coordination and timing. Currently greyed out; enable it by editing the source and rebuilding. |

### Memory and advanced modes

| Option | Description |
|---|---|
| **Cross-game experience memory** | When enabled, the results of each game are distilled into experience and stored in a local database. In later games, similar situations retrieve that experience. It stays on local disk; only distilled conclusions are stored, not full raw logs. When off, every game starts from a blank slate. This is independent of reasoning strength. Off by default. |

The following modes are currently greyed out and require a source edit and rebuild:

| Option | Description |
|---|---|
| **Alliance mode (source build only)** | Lets computer factions form teams. Teammates share vision and fight together against factions outside the team, including the human player. When off, everyone is an enemy and team settings are unavailable. When on, the number of teams can be set and the human player can be placed on a team with AI. In this mode, it is strongly recommended that the human ally with some AI factions; otherwise several AI factions combine their armies and information and the game becomes extremely hard. |
| **Faction council (source build only)** | After forming an alliance, the allied lords first meet to agree on an overall plan, then return to their own factions to issue orders to their heroes. Requires alliance mode. It can be combined with the Lord council: the cross-faction meeting happens first, then the local meeting. Model calls increase significantly. |
| **Lord council (source build only)** | Within one faction, the AI Lord meets with each hero: heroes propose plans and challenge each other, then the AI Lord arbitrates and issues unified tasks. It can be combined with the faction council. Model calls increase significantly. |
| **Council frequency (Monday to Sunday)** | Each council has its own set of weekday checkboxes. A council meets only on the checked days. Only Sunday is checked by default. Currently greyed out. |

> Council modes use a large amount of compute. The original developer had no budget to test them; interested developers must edit the source, enable them, and rebuild.

## Before you run

### Requirements

- 64-bit Windows 10/11;
- a legal copy of Heroes III game data (`Data`, `Maps`, `Mp3`, etc.);
- a compiled VCMI runtime;
- Node.js 22 or newer, used to run the local AI service;
- a working model API endpoint and key.
- language setting: userdata/config/settings.json

The repository does not contain original Heroes III game data or an ISO. A source release does not contain `build` artifacts or `agent/node_modules`; first-time users need to build and install the agent dependencies.

### Point to your Heroes III data

Edit this file in the project root:

```text
heroes3_path.txt
```

Put one path on a line. The recommended value is the Heroes III root directory, the one that contains `Data`, `Maps`, and `Mp3`:

```text
C:\Games\Heroes3
```

You can also point directly to the `Data` folder; the program resolves the parent automatically:

```text
C:\Games\Heroes3\Data
```

`#` comments are supported:

```text
# My Heroes III directory
C:\Games\Heroes3
```

Then run `启动游戏.bat`. The script reads this path and gives it to VCMI. You do not need to copy Heroes III files into `userdata`.

> Running `VCMI_client.exe` directly does not read this setting. Use `启动游戏.bat`.

### Configure the model service

Edit:

```text
agent/models.json
```

`active` selects the model service to use. Put the real key in `agent/.env` or in a system environment variable; `models.json` only stores the environment variable name. Multiple providers can be listed in `providers`; change `active` to switch.

See [docs/TECHNICAL.md](docs/TECHNICAL.md) for the minimal example and full field list.

### Start

```text
启动游戏.bat
```

The script checks the runtime, syncs configuration and VCMI's bundled Mod, reads `heroes3_path.txt`, starts the local AI service if it is not already running, and then launches the VCMI client.

AI service log:

```text
userdata/logs/vcmilord-agent.log
```

## Current limitations

- Only tested on Windows with VCMI 1.7.5;
- requires an external model API, which adds cost and latency;
- requires running an extra Node.js AI service;
- no graphical Heroes III directory picker yet; use `heroes3_path.txt`;
- plan quality depends on the model and API service;
- game data must be supplied by the player;
- this is an unofficial VCMI version and does not include original Heroes III game data or an ISO.

## Origin and license

This project is a modified fork of VCMI, based on VCMI 1.7.5.

- VCMI source code: GPL-2.0-or-later; see `license.txt`;
- VCMI bundled assets (`Mods/vcmi`): CC-BY-SA 4.0;
- Original Heroes III game data: not included; users must own a legal copy;
- This is an **unofficial** fork and does not claim to be official VCMI;
- The VCMI name is kept only to describe the origin and compatibility target.

Upstream project:

```text
https://github.com/vcmi/vcmi
```
