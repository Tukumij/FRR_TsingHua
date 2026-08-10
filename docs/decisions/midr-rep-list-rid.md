# REP_LIST 加 rid（真名）栏：根治 dual-ctx 假失败

- 日期：2026-07-21
- 状态：✅ 已实施（协议版本 v1 → v2）
- **⚠ 08-10 实测更正（保底轮 2 批 1）**：v2 rid 栏是**缩窗不是根治**——rid 回填靠引导按 transport 反查自己的节点表，join 抢在引导收敛前（种子自举 10s vs 12 台同时重启）反查返回 0、收方照走占位路，影子条目实测复现（占位 + 真名两条并存、CL 锚点挂在影子上）。**08-10 定案（轮 2 批 1.5 执行）：手配来源（`midr rep group`）与 rid=0 占位兜底路一并删除**——目录改纯推导（条目键即真名、rid 恒有），rid=0 从协议合法值变为**异常值（告警 + 跳过该条，不建占位不探测）**；wire 帧不动、协议不升版；CL 侧兼容双查的 transport 回落分支成死代码，留待对接轮清理。定案全文见 `docs/群间保底连接/轮2/轮2执行计划.md` 答疑 92。
- 关联：§8.12 尾「links 双键根治（统一键）」的 rep 侧落地；批注 36/38/39/40（方案论证）、52-57（实施轮答疑）

## 1. 问题（dual-ctx 假失败）

群代表目录（REP_LIST_RESP）条目只有（群号、transport 地址、ASN）三样，**没有 router-id（真名）**。新节点 join 探群代表时：

1. 探测框架要求"目标先在 global_view、以真名为键"（`midr_pm_add_target` 按 node_id 查条目、取 transport 发包）；
2. 真名不知道 → 只好**拿 transport 地址冒充真名**建占位条目（`midr_join_on_rep_list`）；
3. 稍后该代表的正式身份到达（MEMBER_LIST 带 rid / Node NLRI 自报），又以真名建了**第二条**条目；
4. 同一台机器两条表项、两个探测 ctx 朝**同一地址**发包；
5. PM 按来源地址归属回复（`pm_ctx_find_by_ip_cb`），两个 ctx 同地址只命中其一——另一个永远收不到回复，日志持续刷假失败。

cl-test 实测（g1a：真名 `10.0.11.1`、地址 `10.10.11.2`，同一台机器同一时刻两行）：

```
node=10.0.11.1/32  status=0 failures=0   st_loss=0.0      ← 真名 ctx，正常
node=10.10.11.2/32 status=1 failures=705 st_loss=1.000000 ← 假名 ctx，假失败
```

不影响 RECOMMEND/JOIN 判定（决策读的是真名条目数据），但假失败行每秒刷屏，排障噪声极大。

## 2. 候选方案与选择

| 路 | 做法 | 评价 |
|---|---|---|
| **a（选定）** | REP_LIST 条目加 rid 栏，join 一开始就按真名建条目 | **唯一根治**：冒充从源头不再发生；协议归我方 ctrl 层，名正言顺；rep 探测键与全局 node_id 约定统一（§8.12 尾"统一键"的 rep 侧） |
| b | 占位条目在学到真名那一刻合并掉 | 治标：协议仍无真名、冒充手法保留；探代表阶段（60s 热身窗）不能合并（CL 按地址查链路会断档）→ 多一段状态机；边角时序下假失败照旧 |
| c | PM 把回复喂给所有同地址 ctx | 纯动队友 PM 内部；冗余条目仍在，脏数据双份 |

批注 39 拍板路 a +"先做后通知"；批注 52 实施前复核维持原案。

## 3. 设计要点（三护栏）

### 护栏①：CL 兼容双查（全方案唯一动队友文件的一刀）

探测键换真名后，CL 选代表按地址查链路必落空（`cl_find_link_by_ipv4(gv, &r->rep_transport)`）→ 不改则 RECOMMEND 失明、永远 CREATE。改成**先按 rid 查、无数据退回按 transport 查**（`bgp_midr_cl.c` cl_handle_rep_probe_done，约 6 行）：rid=0 的条目走到的仍是原来那行，行为逐字节不变。注释标"过渡、CL owner 可改写"，落地当天字条知会（护栏③）。

### 护栏②：手配条目回填 + rid=0 向后兼容

目录条目两个产地：手配 `midr rep group ...`（命令无 rid 栏，天生空缺）与 global_view 推导（按真名存表，rid 现成）。打包应答时：

- 学来的条目自带 rid 直接用；
- 手配条目在**应答时刻**按 transport 反查节点表回填（新 helper `midr_nds_rid_by_transport`，含 self——引导节点手配自己是标准姿势，self 条目启动即有、反查必中）；
- 仍查不到 → wire 填 0，收方走旧占位路径，**最坏 = 与 v1 完全一样**。

时序窗口（批注 55/56）：反查是每次应答现查现填，引导节点刚重启、视图未收敛时个别"别家代表"条目填 0 降级旧路，下次应答自愈；全网冷启（种子自举 10s 撞收敛期）同理。不做"等学全再答"——手配条目可能指向已报废机器，等 = join 永久卡死，可用性 > 日志美观。

### 护栏③：改动当天四句话字条

动了队友文件一刀 + 改了 5859 wire 格式，当天知会（改了啥/为啥/双查是过渡可改/怎么回退），别让队友从合并冲突里自己发现。

## 4. 实施摘要

- **wire**（`bgp_midr_ctrl.h`）：`struct midr_ctrl_rep_item` 尾部加 `rep_rid`（12B→16B）；`MIDR_CTRL_MSG_VERSION` 1→2（5859 既定混跑不兼容，错版包显式丢弃留清晰日志）。
- **内存目录**（`bgp_midr.h/.c`）：`struct midr_rep_entry` 加 `rep_rid`；`midr_rep_dir_add` 加参（去重命中时 rid 非 0 才刷新——后到的无 rid 条目不得抹掉已知真名）。
- **发包侧**（`bgp_midr_ctrl.c` build_rep_list）：来源一回填（护栏②）、来源二直接抄 `ne->node_id`。
- **收包侧**（recv_rep_list）：多拆 rid 一栏存进 rep_dir。
- **主刀**（`bgp_midr.c` midr_join_on_rep_list）：rid 非 0 且非自身 → 以真名为键建条目（transport 照灌，PM 自然"按真名查、朝地址发"）；后续 MEMBER_LIST/Node NLRI 同键命中同一条，**dual-ctx 从源头消失**（`midr_pm_add_target` 幂等，不再起第二个 ctx）；rid=0 → 旧占位路一行不动。守卫：rid 是自己时不按真名建（防撞 self 条目）。
- **CL**（`bgp_midr_cl.c`）：护栏①双查。
- **展示**（`bgp_midr_vty.c`）：`show midr reps` 本地 rep_dir 段加 rid 显示（未知显 `-`）。
- **PM/RECOMMEND 零改动**：PM 本来就按键查条目取 transport 发包；RECOMMEND 里带的是 transport（发 MEMBER_LIST_REQ 要用地址），维持不变。

## 5. 验证（netns cl-test，旧败新过）

2026-07-21，8 节点 netns cl-test（跑法/坑见 `docs/midr-test运行手册.md` 与 §8.31 决策文档 §5 四坑）：

| # | 判据 | 旧（b7f7403） | 新（实测） |
|---|---|---|---|
| V1 | newnode 假失败行 `node=10.10.11.2/32 … st_loss=1.000000` | 有（failures 705+ 持续刷屏） | **0 次**；假名键 `node=10.10.11.2` 全日志 0 次 |
| V2 | 探代表按真名起探测 | 无（键=transport） | `start probing 10.0.11.1/32 -> 10.10.11.2`、`10.0.21.1/32 -> 10.10.21.2`（真名键→地址发包；g1a 手配条目 rid 为**应答时刻反查回填**，护栏②生效实证） |
| V3 | 主链路判定 | PASS | RECOMMEND 群 1（rtt≈3.3ms，g2a 50ms 落选）→ JOIN 群 1（5/5 好链路）→ run_test **PASS** |
| V4 | `show midr reps` rid 列 | — | newnode（学来）`rid 10.0.11.1/10.0.21.1`；g1a（手配）`rid -`（内存无 rid，回填只上 wire——两个产地一眼可辨） |

旁证：全部探测 ctx 均为真名键；g1a 在成员段未再起第二个 ctx（`midr_pm_add_target` 同键幂等命中）；落选代表 g2a 单 ctx 正常收包（rtt≈50ms/loss=0），不再残留"地址冒充键"条目。

**V5 rid=0 兼容路（变体轮）**：g1a 临时加一条指向不存在地址的手配条目（`midr rep group 3 transport 10.10.99.9`，反查必失败 → wire rid=0），重跑一轮：newnode 对它按旧占位路建条目（`start probing 10.10.99.9/32 -> 10.10.99.9`，键=地址冒充，v1 行为原样）、探测真失败（st_loss=1.0，地址确实不存在）、CL 因无数据不选它，RECOMMEND 群 1 / JOIN 照旧 **PASS**——协议向后兼容端到端成立。变体配置测后已还原。

**脚手架坑补记**：§8.31 决策文档 §5 坑 3（`pkill -f` 自杀）本轮再踩出新形态——即使"单独一条命令"跑 `pkill -9 -f "libs/bgpd -f"`，模式串出现在发起它的 shell 包装进程 cmdline 里照样连自己一起杀（目标进程其实已杀掉，但命令链 SIGKILL、退出码误导）。稳妥写法：`pkill -9 -f "[l]ibs/bgpd"`（方括号技巧使模式不匹配自身字面量）。另：清理 netns 别用 `ip -all netns delete`——宿主若有 containerlab 部署会被连带删光，用 `for ns in $(ip netns list | awk '/^ns-/{print $1}')` 只删 cl-test 自己的 `ns-*`。

## 6. 遗留

- LEAVE/占位残留等与本专题无关的既有 stub 不变。
- 手配且反查不到的角落条目仍走占位路（设计内兜底）；lab 默认纯推导，基本绝迹。
- CL 双查是过渡形态，最终形态由 CL owner 定（字条已告知）。
