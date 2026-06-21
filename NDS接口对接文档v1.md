# NDS 模块接口对接文档 v1

---

## 1. NDS 实现的接口

### I-5：PM → NDS，链路状态更新

```c
void midr_nds_on_link_update(struct bgp *bgp,
                              const struct prefix *node_id,
                              enum midr_link_status status,
                              uint32_t consecutive_failures,
                              const struct midr_link_metrics *short_term,
                              const struct midr_link_metrics *long_term);
```

**⚠️ 待讨论（PM/CL 队友）**：`midr_nds_should_notify_cl()` 的触发条件。

---

## 3. NDS 主动触发 I-3 的场景

```c
/* 能力更新，内部补充调用 midr_nds_notify_cl(bgp, CAPABILITY_UPDATE) */
void midr_update_capability(struct bgp *bgp, uint32_t new_caps);
```

| 触发来源 | trigger_type |
|---|---|
| `midr_update_capability()` 本节点能力变化 | `CAPABILITY_UPDATE` |
| `midr_node_list_update/remove()` 节点新增或失效 | `NODE_CHANGE` |
| I-5 链路质量变化（满足 `should_notify_cl` 条件） | `REP_PROBE_DONE` / `MEMBER_PROBE_DONE` |
| PERIODIC_SYNC 定时器到期 | `PERIODIC_SYNC` |

---

## 4. E-1：Link NLRI 发起

```c
static void midr_e1_write_to_bgpls(struct bgp *bgp,
                                   const struct prefix *node_id,
                                   const struct midr_link_metrics *short_term);
```

**⚠️ 待确认（PM/CL 队友）**：Link NLRI 的描述符由哪方负责构建？

---

## ~~5. 对 Phase 3 洪泛控制模块提供的接口~~

```c
uint32_t midr_local_group_id(struct bgp *bgp);
uint32_t midr_node_group_id(struct bgp *bgp, struct in_addr router_id);
bool     midr_peer_same_group(struct bgp *bgp, struct peer *peer);
```

**⚠️ 待讨论（Phase 3 负责人）**：以上接口是否满足过滤逻辑需求？

---

## 6. 对其他大模块提供的数据

```c
/* 节点列表，直接读取 */
/* bgp->ls_info->midr_nodes */

/* 全局拓扑视图（节点 + 链路质量 + 群组映射），按需查询 */
const struct midr_global_view *midr_get_global_view(struct bgp *bgp);
```

CL 通过 I-3 推送获取；其他需要拓扑的模块（如 Phase 4 路径计算）调此接口主动拉取。

---

## 8. 当前代码缺口

| 缺口 | 说明 |
|---|---|
| `midr_nds_on_link_update()` | 函数体待实现 |
| `midr_nds_on_cluster_decision()` | 函数体待实现 |
| `midr_node_entry` 链路字段 | 需新增 `short_term`/`long_term` midr_link_metrics |
| `midr_global_view` 数据结构 | 需与接口文档对齐 |
| `midr_ctrl_on_node_update()` 调用 | 目前注释掉，待确定启用条件 |
| Sequence Number（TLV 1181） | 需在 `bgp_ls_info` 加 `node_seqno`，发时递增，收时比较 |

---

## 9. 待讨论事项

| 事项 | 对象 |
|---|---|
| `midr_nds_should_notify_cl()` 触发条件 | PM/CL 队友 |
| E-1 中 Link NLRI 描述符由哪方构建 | PM/CL 队 |
| **BGP-LS 传播范围契约**：连通拓扑内，是否保证每个 MIDR 节点最终都能收到其它任意节点的 Node NLRI（TLV 1185/1187/1188）？答 YES → 视图天然完整，无需周期发现；答 NO（按 scope 洪泛）→ 需对 Node NLRI 放宽或在代表层做跨群对账 | 洪泛控制模块（④）队友 |
