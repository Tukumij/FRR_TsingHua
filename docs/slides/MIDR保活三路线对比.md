---
marp: true
theme: default
paginate: true
style: |
  section {
    font-family: "Microsoft YaHei", "SimHei", sans-serif;
    background: #ffffff;
    color: #1f1f1f;
    font-size: 24px;
    padding: 42px 58px;
    line-height: 1.45;
  }
  h1 { color: #1f3864; font-size: 1.35em; }
  h2 { color: #1f3864; font-size: 1.15em; border-bottom: 2px solid #1f3864; padding-bottom: 6px; margin-top: 0; }
  h6 { color: #666; font-weight: normal; font-size: 0.62em; margin: 4px 0 0 0; }
  table { font-size: 0.66em; width: 100%; border-collapse: collapse; }
  th { background: #eef1f6; color: #1f3864; }
  th, td { border: 1px solid #c9cfd8; padding: 5px 9px; }
  strong { color: #1f3864; }
  section.lead { justify-content: center; text-align: center; }
  section.lead h1 { font-size: 1.7em; border: none; }
  section.lead p { color: #555; }
  ul { margin: 0.35em 0; }
  li { margin: 0.18em 0; }
  .small { font-size: 0.78em; color: #444; }
---

<!-- _class: lead -->
<!-- _paginate: false -->

# MIDR 成员判活：移交后的三条路线

BGP 默认保活机制与 wlk liveness 机制的定位对比

2026-07-30 · 三方对齐讨论

---

## 机制说明：三层保活各管什么

| | BGP 原生保活 | MIDR 节点心跳（现状） | wlk liveness（分支） |
|--|--|--|--|
| 对象 | 会话（每条 peer 连接） | 节点（全网节点表条目） | 节点，加判死质检 |
| 心跳 | 每会话 KEEPALIVE（60s，独立线程） | 每 5s 重发本机 Node NLRI（泛洪） | 沿用 NLRI 载体，周期可配 |
| 判死 | hold timer 180s 或 TCP 断 | 各节点独立 15s expire，直接删表 | 15s 只入 SUSPECT，邻居投票够多数才删 |
| 后果 | 拆会话 + 撤该 peer 路由 | 删表 + 拆 overlay 会话 + CL 重决策 | 同左，但 SUSPECT 阶段可无代价回滚 |

**两个关键事实**

- BGP 判死结论只被本地消费：外界看到的是"经它的路由被撤"——语义是**路没了，不是人死了**
- 成员表**不消费会话信号**（无 peer-down 钩子）：会话断 ≠ 删成员，两个方向都对不上（多跳会话断可能只是中间路径抖动；僵尸节点会话仍 Established）

**移交后的前提**：Node NLRI 收发归第二组，成员表只能读其远端视图接口；节点存亡按**塌缩**规则判定——"最高版本全部合法非 stale 路径消失 → 对象退出视图"（BGP 默认行为在 LSDB 层的解读，非新探测机制）

**wlk 判死三步**：起疑（超时只隐身不删）→ 确认（邻居投票，一票"听得到"即翻案）→ 传讯（DEAD 逐跳转发）

---

## 三条路线（移交后成员判活的候选形态）

**路线 A：远端视图 + SUSPECT 缓冲**
≈ BGP 默认保活（经视图放大为对象存在性）**+ 误判缓冲**。不发心跳、不投票；视图说"没了"先隐身，快速恢复零代价，真死到期再删。

**路线 B：自建判活（wlk 全形态）**
心跳换 UDP:5859 载体继续发 + 邻居投票 + DEAD gossip。判活语义与路由语义**彻底解耦**。心跳一旦离开 NLRI，投票与 gossip 即为必需件——**全有或全无**。

**路线 C：纯 BGP 默认**
对象退出视图**立即**删成员、拆会话、CL 重决策。零自建代码。

| 组件 | 路线 A | 路线 B | 路线 C |
|--|--|--|--|
| 心跳载体 | 不需要 | 必需（改 UDP） | 不需要 |
| SUSPECT 缓冲 | **保留** | **保留** | 裁 |
| 邻居投票 | 裁（全路径消失已含隐式多点印证） | **必需**（唯一判死依据） | 裁 |
| DEAD gossip | 裁 | **保留**（结论传播载体） | 裁 |

---

## 好坏对比

| 维度 | 路线 A（视图+缓冲） | 路线 B（自建判活） | 路线 C（纯默认） |
|--|--|--|--|
| 误报处置（闪断 / GR / 收敛过渡） | 隐身数秒，可无代价回滚 | **根本不误报**（在场证词：邻居仍听得到心跳） | 每次付全价：全网删表 + 拆会话 + CL 重决策，恢复再来一轮 |
| 真死感知时延 | holdtime 量级（~180s）+ SUSPECT 窗口 | **15s 量级**（误判代价低，定时器敢调短） | holdtime 量级（~180s） |
| 僵尸节点（主循环卡死） | 探不到（keepalive 独立线程仍喂 hold timer） | **15s + 投票判出**（心跳与功能同循环） | 探不到 |
| 对第二组接口依赖 | 强（三问答案定可行性） | 无（UDP 通道自主） | 强 |
| 工程 / 维护成本 | ≈0（SUSPECT 已实现、纯被动、无流量） | 自建活性面 + 双真相源仲裁 + wlk 分支换载体 | 0 |
| 独有风险 | 真死晚删几秒 | UDP 无鉴权攻击面；证人不足则判死悬置 | 滚动升级 = 计划内必中（自身重启所有会话同断，无冗余可吸收） |

<p class="small">塌缩的杀伤没有中间档：冗余拓扑下单链路闪断被"隐式多点印证"完全吸收（零影响）；路径全灭（单接入 / bgpd 重启）则全网付全价。</p>

---

## 建议与待决

**建议排除 C**：相对 A 仅省一个已实现的纯被动组件（≈0），却把每次视图误报暴露为全价；其中 bgpd 滚动升级是**计划内、必然发生、必然打中**的场景，不是低概率意外。

**A 为默认路线**：以 ≈0 成本把误杀代价从"两轮全群重收敛"降为"几秒隐身"。不解决的问题要明示：判死标准仍是缺席证据、僵尸探不到、感知时延 ~180s。

**B 为条件升级**，任一成立即启用：

- 三问答案不友好（无 withdraw 回调 / 轮询过慢 / 视图语义不稳）
- 180s 量级感知时延不可接受
- 僵尸场景被认定必须覆盖

**两道分界题**：① 每次滚动升级付一轮全群重收敛，接受吗？——不接受则 C 出局；② 180s 感知 + 僵尸盲区，接受吗？——接受则 A 够用，不接受则 B。

**待第二组确认（《致第二组》三问）**：① "全路径消失"退出视图是否触发 `remote_node_withdraw`；② v1 回调做不做，只有查询式则读取节奏如何；③ 闪断/GR 窗口视图是否呈现"消失+再现"。——答案直接决定 A/C 可行性与 SUSPECT 必要度。

---

## 附：僵尸盲区的机理（主循环卡死为何 BGP 探不到）

bgpd 是多线程进程，FRR 的分工设计：

| 线程 | 职责 | 主循环卡死时 |
|--|--|--|
| **主线程（事件循环）** `lib/libfrr.c: frr_run` | BGP 状态机、hold timer、路由处理、CLI、**全部 MIDR 逻辑**（心跳定时器、节点表、PM/CL 决策） | **大脑停转** |
| keepalive 线程 `bgp_keepalives.c` | 专职周期发 KEEPALIVE（特意独立：主循环忙时会话不抖） | **照常发包** |
| IO 线程 `bgp_io.c` | 报文收发搬运 | 收包入队，无人消费 |

**推理链**

- 对端视角：KEEPALIVE 仍按时到达 → hold timer 被喂饱 → 会话保持 Established，永不报警
- 本端视角：hold timer 自己也是主循环上的定时器 → 同样永不触发
- 结果：两侧会话皆活、对象永留视图——**keepalive 只证明"管道活着"，证明不了"功能活着"**
- 节点心跳（Node NLRI / UDP）是主循环上的定时器回调，与它要证明的成员功能**同循环共存亡**：主循环一卡心跳即停，其余节点 15s + 投票即可判出（路线 B）；A/C 无心跳，僵尸永留视图，甚至可能被 CL 选为群代表
