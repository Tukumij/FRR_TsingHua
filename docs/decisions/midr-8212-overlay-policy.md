# RFC 8212 与 MIDR overlay 会话：判据认标记，不挂 route-map

> 2026-08-12 拍板并实施（保底轮 2 批 4）。取代母稿《方案定稿》原「方案②：整形 helper 里
> 程序化挂 permit route-map，创建 + 绑定两步都做」的**实现方式**；要解决的问题与结论不变。
> 论证与三方案对比存档 = `docs/群间保底连接/轮2/批次记录/问题/待拍板-8212实现路与手配边被拆.md`。

## 1. 问题

RFC 8212：eBGP 邻居没配路由策略就一条路由不收不发（防误泄露）。FRR 默认执行、**对所有
地址族生效，BGP-LS 也在内**。MIDR 的 overlay 会话是代码在运行时 `peer_create` 出来的，
不可能有 frr.conf 里的策略配置，于是**被双向拦死**。

12 节点老 lab 一直没暴露，是因为每份 conf 都写了 `no bgp ebgp-requires-policy`；
新台子（批 4，MIDR 节点互不直连、会话全多跳）有意不写——那开关**整实例生效**，
写了连 overlay 一起放行，8212 就永远不会触发。

**旧败实测**（新台子，修前）：

```
b1# show bgp neighbors 10.99.0.102
  Inbound updates discarded due to missing policy
  Outbound updates discarded due to missing policy
日志：10.99.0.104(Unknown) [Update:SEND] UNK prefix EBGP outbound policy not properly setup...
后果：b1/b3/r1/r2 的 show midr nodes 都只有自己一条 —— LS 完全不通
```

## 2. 结论

**`bgp_route.c` 的两个策略判据各加一句：peer 带 `PEER_FLAG_MIDR_OVERLAY` 即返回 true。**

- `bgp_outbound_policy_exists()`（约 :7994）
- `bgp_inbound_policy_exists()`（约 :8008）

理由：8212 防的是"没配策略就把路由泄露给外部"。MIDR overlay 会话**只载 MIDR 拓扑情报、
不喂转发面**（建连整形 `midr_nds_ctrl_setup_overlay_peer` 已撤 FRR 自动附送的 IPv4 单播，
见 `midr-overlay-underlay-layering.md`）、**不出本管理域**，本就不在这条规矩射程内。
把这个既成事实写进判据，比造一个只为"骗过检查"的配置对象诚实。

**新过实测**：`missing policy` 行归零；5 台引导节点表互见（各 5 条，全带 Bootstrap 位）；
群节点仍 0 会话——那是挂靠未落地（批 5），与 8212 无关。

## 3. 选 C 不选 A/B：因为 A/B 会造一个"运维能删掉的单点"

原方案②（程序化建 permit route-map）落地时撞到两条硬事实：

1. **FRR 没有可用的对外 API 建带表项的 route-map**——`route_map_index_add()` 是
   `lib/routemap.c` 里的 `static`；CLI 那条 `route-map X permit 10` 走 northbound（YANG）。
2. **空 route-map = deny all**——`route_map_apply_ext()`：
   `if (map == NULL || map->head == NULL) → RMAP_DENYMATCH`（`lib/routemap.c:2600`）。
   所以"只 `route_map_get()` 建个空壳再绑上"是最糟的做法，与"只绑名字不建实体"同罪。

于是只剩三条路，选 C：

| | 做法 | 否决/采纳理由 |
|---|---|---|
| A | 导出 lib 的 `route_map_index_add` 再 get+add+bind | **否**：动 `lib/`（FRR 上游公共代码，交付 diff 扎眼、同步上游易冲突）；且造出的 route-map 进 running-config，运维一条 `no route-map` 就能**无声**断掉全网 overlay 的 LS |
| B | 合成 vty 跑 `cmd_execute("route-map … permit 10")` | **否**：vty/northbound 管道细节多、出错隐蔽，非常规内部用法；"运维可删"的故障模式与 A 相同 |
| **C** | 判据认 `PEER_FLAG_MIDR_OVERLAY` | **采纳**：两行；不造幽灵配置对象；underlay 零影响；语义直白 |

另有一条捷径 `peer->sub_sort = BGP_PEER_EBGP_OAD`（判据里直接返回 true）**未采用**：
OAD（一个管理域内的 eBGP）会连带改属性处理语义，副作用不止 8212。

## 4. 代价与已知取舍

- **动了 `bgp_route.c`**（bgpd 自己的文件，非 lib），在保底轮 2 执行计划 §2 的文件清单外，
  已记入"动了清单外文件"，进轮 C 交付说明。
- **TLV 过滤的挂钩点**：A/B 那张 route-map 理论上可以直接加条款按 TLV 过滤脏数据，C 没有
  这个现成挂点。**不构成实际代价**：① 至今没有"按 TLV 过滤"的需求，真要做是另一个专题，
  且更可能落在 MIDR 自己的解析层（`bgp_ls_nlri.c` 收包路径）而不是 route-map；
  ② 5859 控制通道的鉴权本来就不走 route-map（闸门里另留了位）；
  ③ 真需要时再挂 route-map 也不迟——C 与 A 不互斥，C 只是"默认放行"，届时给特定 peer
  额外绑一张真有条款的 route-map，判据照样成立。
- **不影响 underlay**：判据只认我方标记，运维原生会话的 8212 行为一字未改。

## 5. 关联

- `midr-overlay-underlay-layering.md`——`PEER_FLAG_MIDR_OVERLAY` 的来历与 ⑦ 会话归属守卫
  （双条件之一就是这个标记）。**同一个标记现在担三职**：拆除权判据（⑦）、整形出身标记、
  8212 豁免判据。
- 分家/迁 MIDR-LS 时（对接第二组轮 4/5）：⑦ 守卫的"只载 BGP-LS"签名判据要跟着改，
  但**本判据不受影响**——它只认标记这一半。
  ⊕ **2026-08-24 已兑现，预见成立**：件②（轮 4）撤 (4,8) 换 (4,9) MIDR-LS，本判据
  **一行未改、照常生效**。⚠ 顺带更正上文一处过时表述：正文与代码注释原写"只载 BGP-LS
  拓扑情报"，件② 之后 overlay 载的是 **(4,9) MIDR-LS**，已改。理由本身更强了——(4,8)
  好歹是 FRR 原生族，(4,9) 是纯 MIDR 私有族，"不喂转发面、不出本管理域"更纯粹。
  ⊕ 这也是当初否掉 A/B（程序化建 route-map）的一笔额外红利：route-map 绑在具体 AF 上，
  换族时得跟着改一遍；认标记则与地址族无关。⚠ 注意 8212 检查本身是 **per-AF** 的
  （`bgp_outbound_policy_exists(peer, filter)` 的 filter 取自 `peer->filter[afi][safi]`），
  换族后 (4,9) 同样要过这道检查，靠的正是这个与族无关的标记判据。
