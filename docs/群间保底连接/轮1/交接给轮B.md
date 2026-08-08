# 保底轮 1 → 轮 B 交接

> 2026-08-09 写。轮 1（执行总纲步 1.5）已完成。
> 轮 B 开工前必读顺序：**执行总纲三处**（分轮表自己那行 / 总执行顺序 / 实验与验证规矩）→ `轮0/核对-zhc改动逐处.md` §D2+§G → 本文 → `轮1/轮1执行计划.md` §2（台子怎么搭）与 §3（保活实验怎么做）。

## 1. 轮 1 最终范围

| 项 | 结果 |
|---|---|
| 命令体检（24 处 `install_element` 全覆盖） | ✅ 产出 `轮1/体检-命令状态表.md`，提交 `b3fd855` |
| C-6 / C-7 / C-8 / C-10 / C-11 五个小改动 | ✅ 全部旧败新过，提交 `2e1e340` |
| **C-9 transport 地址自动推导** | ❌ **评估后取消**，见 §3 |
| 收尾顺手（08-09） | ✅ `midr rep group` 加引导节点守卫 + 可选 `router-id`、`show midr reps` 下半段只对引导节点显示（`6c86b6f`）；`midr bootstrap` 回显纠正 + 文档纠错七处（`5d2e398`） |

原计划的"六个小改动"实为五个 + 一个取消。①②④ 搭台子与保活实验早已挪轮 B、③ 分家预演已删除（08-08 收窄，总纲已记）。

## 2. 五项改动的验证记录

全部在 12 节点 clab（`containerlab/midr-join.clab.yaml`）实测，每项都有改动前的对照。

| 改动 | 做了什么 | 旧败（改动前实测） | 新过（改动后实测） |
|---|---|---|---|
| **C-6** | `show midr join` 加 `Configured gid`，未配印 `-` | 配置群号无任何命令可看，只能看到运行值 `Local group-id` | g1a（配了 `midr group-id 1`）→ `Configured gid : 1`；newnode（没配）→ `-`，与 `Local group-id : 0` 区分得开 |
| **C-7** | 加 `Anchor cands`，读 `anchor_group_id[2]`，两槽皆空印 `(none)` | 看不到 join 时正在评估哪两个备选群 | 采样到真数据：`probing-reps` 阶段 `(none)`，进 `probing-members` 后 → `Anchor cands : 2, 3` |
| **C-10** | `Members linked` 改实时统计（三级判定） | ① g1a 显示 `0`（它静态配群、从没走过 JOIN，死数没人写）② newnode 拆掉 g1d/g1e 后实际同群会话 5→3，仍显示 `5` | 三级判定全验：`probing-reps`/`probing-members` → `(加入中，请稍候)`；未入群 newnode → `-`；稳态 g1a → `4 (同群且已邻接)`、newnode → `5` |
| **C-11** | 口径落进输出：`Members linked` 标 `(同群且已邻接)`；`show midr neighbors` 表尾按 State 过滤计数 | 表里 Established 与 Active 混列，数行数会把没建起来的算进"已建会话" | 造混态实测：表内 7 行（6 Established + 1 `Idle (no route)`），计数仍报 **6**；零会话时走 `!any` 分支不打印计数 |
| **C-8** | `midr role group-rep` 两道守卫 | ① 体检时 group-0 的 newnode 敲下去**成功**，给 group-0 节点挂上 GroupRep ② g1b（群 1 已有代表 g1a）敲下去**成功**，当场造出双代表 | 守卫①：group-0 → `% 本节点当前无群号（群 0 不得设代表）`，能力位保持 `none`；守卫②：g1b → `% 群 1 已有代表 10.0.0.11——当前不支持双代表…`；幂等：g1a 自己是代表，重复敲仍放行（守卫②跳过自己） |

编译零新增告警（`bgp_midr_nds_vty.o` 干净；`bgp_midr_pm.c` 那两条 `-Wbad-function-cast` 是既有的，本轮未碰 PM）。

**这五项只落在一个文件** `bgpd/bgp_midr_nds_vty.c`（+120 / −3）。⚠ 但**整个轮 1 动过三个文件**——收尾那两笔另外改了 `bgpd/bgp_midr_nds.c`（bootstrap 两分支日志）与 `containerlab/configs-midr/g1a/frr.conf`（群 2 那条加 `router-id`）。全程无新增文件，`subdir.am` 未动。

## 3. C-9 取消：结论与查实的两条事实

**定案（用户，08-09）：不做。理由 = 效益低、成本高。**

评估过程中查实两条事实，**留档防止以后重走一遍**：

1. **`router_id_zebra` 不保证是可绑的本机地址。** `router_id_get()`（`zebra/router-id.c:61`）取值顺序：① 运维显式配的 `ip router-id A.B.C.D`——**任意值，不要求本机存在**；② loopback 里最大的；③ 全网卡里最大的。只有 ②③ 才必然是真实地址。lab 里 zebra 层没配 router-id、走了 ②、恰好等于 loopback，**正是这种巧合掩盖了问题**。硬用的代价：PM `bind()` 失败、控制通道绑源失败，最糟的是 TLV 1188 把不可达地址通告出去污染别人视图。

2. **"配置读完就地挑一个地址"办不到。** 配置确实是顺序执行的（`config_from_file()`，`lib/command.c:1317`，逐行 `while (fgets(...))`，单线程），所以"读完就知道有没有配 transport"成立；**但** bgpd 手里的接口地址不是自己读内核的，是 zebra 经 zclient 推来的（`bgp_interface_address_add` 挂在 `[ZEBRA_INTERFACE_ADDRESS_ADD]`，`bgp_zebra.c:4458`），配置读完那一刻 zclient 还没连上、**接口表是空的**。所以无论用 `router_id_zebra` 还是自己扫接口，都得等——这个数据依赖躲不掉，也正是成本的来源。

→ 今后若再有人提"不配 transport 等于操作事故、加个兜底吧"，先看这两条。**现状维持：transport 必须显式配。**

## 4. lab：开工直接重建，别接着用上一轮的状态

轮 1 期间 lab 被反复折腾（宿主关机三次、验证时留过手配候选和测试垃圾）。**上一轮的状态不值得研究、也不该当基线**，照下面重来一遍最省事：

```bash
cd /home/scripts/TsingHua
# 1. 自检数据面（宿主重启过 veth 就没了）
docker exec clab-midr-join-g1a ip -br addr | grep eth1
# 2. 没有 eth1+ 就重建（netem 会一起恢复）
clab deploy -t containerlab/midr-join.clab.yaml --reconfigure
# 3. 灌二进制
cd frr && for n in g1a g1b g1c g1d g1e g2a g2b g2c g3a g3b g3c newnode; do
  c=clab-midr-join-$n
  docker cp bgpd/.libs/bgpd   $c:/usr/lib/frr/bgpd
  docker cp vtysh/.libs/vtysh $c:/usr/bin/vtysh
  docker exec -u root $c /usr/lib/frr/frrinit.sh restart
done
```

⚠ **bgpd 和 vtysh 两个都要拷** —— 轮 1 改过 `midr rep group` 的命令字符串，只换 bgpd 会让 frr.conf 那行**静默**灌失败。

⚠ **newnode 重建后会自己入群**（种子自举，§5-1）。要"未入网"基线，先清种子表再重启它：

```bash
docker exec clab-midr-join-newnode sqlite3 /var/lib/frr/bgpd.db "delete from midr_bootstrap_seed;"
```

## 5. 体检溢出、轮 B 要当心的四条

1. **种子自举**（§8.31 韧性特性，**不是坑**）：节点只要在视图里见过带 BOOTSTRAP 位的节点，`periodic_sync`（30s）就把它写进 `bgpd.db` 种子表；重启后带 `[seed]` 候选、等 10s（**等网络就绪**）过两道守卫（有候选／无人工命令抢先）自动发起一轮 join。它解决的正是"断电重启后 `midr bootstrap` 一次性命令随进程消失、节点永远闲着"。**对判据无影响**，只有两个实操点：① debug 要在重启后 10s 内开，否则错过 rep 段日志；② 别被"没敲命令 join 就 in-progress"吓到。`no midr bootstrap` 清不掉它（只清内存、不动 db），要回"未入网"基线得清种子表（命令见 §4）。
2. **`show midr neighbors` 混列 Established/Active**：判据**别数行数**，看 C-11 加的表尾计数，或自己按 State 过滤。另注意它靠"激活了 BGP-LS"筛 peer，迁 MIDR-LS 后会失效，**判据别绑死这条命令**。
3. **单边 `midr session` 建不起会话**：eBGP 要两端都配，单边只会停在 `Active`。轮 B"每台引导手工 `midr session` 互指"里的**"互指"是必需的**，不是修辞。
4. **`show midr reps` 是两段、两份数据，别混**（08-09 查证并改过）：
   - **上半段**（表格）= **全网视图**：从节点表按 GROUP_REP 能力位过滤，跟着 NLRI 更新、会 expire，带 Router-ID。**"谁是代表"一律看这里。**
   - **下半段** `Local rep directory` = 本地目录 `rep_dir`，**08-09 起只对引导节点显示**（普通节点上它是 join 那一刻收来的死快照，无刷新无老化，展示只会被误读成"这是配的"）。
   - 下半段的 `rid` 列：手配时带了 `router-id` 参数就有值，没带则为 `-`——应答 REP_LIST 时虽会按 transport 反查真名，但**只填进发出去的报文、不回写本地条目**。所以 `-` 不代表出错。

完整状态表与红线表见 `轮1/体检-命令状态表.md`（§2 状态表 / §3 红线表 / §4 只记档不修 7 条 / §7 lab 状态）。

## 6. 轮 B 装什么（照总纲，此处只留指针）

骨干网 + 闸门（原有）＋ **建场地**（新拓扑，原轮 1 ①②）＋ **④保活验证**。开工前**先复核那个新拓扑是否仍合适**——它是轮 1 时期按当时需求设计的（08-08 提醒，`轮1执行计划.md` §6.4-3）。

轮 1 讨论溢出的轮 B 待办见 `轮1执行计划.md` **§6.3 表中归轮 B 的那 5 条**（该表共 12 行，其余是记档不做/触发式）；分家四件的触发条件是"合并第二组、underlay 撤 LS 那一刻"，不在轮 B。

---

## 批注答疑区
