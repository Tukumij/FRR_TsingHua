# 接口设计文档v1

## **总体架构**


```mermaid
graph TB
    subgraph S1["Stage 1: 邻居关系构建"]
        direction TB
        NDS["邻居发现与选择<br/>(Neighbor Discovery & Selection)"]
        PM["性能测量<br/>(Perf Measurement)"]
        CL["节点分群<br/>(Clustering)"]
    end

    NDS <--> PM
    NDS <--> CL
    PM <--> CL

    NDS -->|"E-1: 邻居质量全图"| S2["Stage 2"]
    S2 --> S3["Stage 3"]
```


具体实现细节参考[接口实现文档v1](https://pcnso5qqe2u0.feishu.cn/wiki/BldKwUGDAiXYxYkGRj1c5jcQnVb)


---


## **第一部分：邻居关系构建内部接口**


### **1.0 模块关系总览**


```mermaid
graph LR
    subgraph 内部接口
        NDS["邻居发现与选择"]
        PM["性能测量"]
        CL["节点分群"]
    end

    NDS -->|"I-1: 节点发现通知"| PM
    NDS -->|"I-2: 停止探测通知"| PM
    NDS -->|"I-3: 全局视图通告"| CL

    PM -->|"I-5: 短期 + 长期链路状态"| NDS

    CL -->|"I-7: 分群推荐与决策"| NDS
```


---


### **I-1：邻居发现与选择 → 性能测量（节点发现通知）**


当邻居发现与选择模块收到新节点信息后，通知性能测量模块对新节点发起探测。


|字段|类型|含义|
|---|---|---|
|`node_id`|`struct prefix`|远端节点 IP 地址（IPv4/IPv6）|
|`source`|`enum { BOOTSTRAP, GOSSIP, MANUAL }`|发现来源：引导节点同步 / Gossip 扩散 / 手动配置|
|`capabilities`|`uint32_t`|节点能力位图（SRv6 / 路由节点 / 引导节点等）|


**触发行为**：性能测量模块为该节点创建探测上下文，开始 UDP 三次握手探测。


---


### **I-2：邻居发现与选择 → 性能测量（停止探测通知）**


当邻居发现与选择模块确认某节点失效（保活超时且多方确认），或因分群变更不再需要对某节点探测时，通知性能测量模块停止探测并清理资源。


|字段|类型|含义|
|---|---|---|
|`node_id`|`struct prefix`|目标节点 IP 地址|
|`reason`|`enum { KEEPALIVE_TIMEOUT, GRACEFUL_SHUTDOWN, ADMIN_DOWN, CLUSTER_CHANGE }`|停止探测原因<br>|


**触发行为**：性能测量模块停止对该节点的探测，删除该链路的性能记录。


---


### **I-3：邻居发现与选择 → 节点分群（全局视图通告）**


邻居发现与选择模块拥有全网视图，当链路状态收集充裕时，将全局视图通告给分群模块。每次通告携带触发事件类型，分群模块据此决定如何处理。


|字段|类型|含义|
|---|---|---|
|`trigger_event`|`enum trigger_type`|触发本次通告的事件类型|
|`global_view`|`struct midr_global_view`|完整的邻居质量全局视图|


**触发事件类型**：


|事件|触发条件|分群模块行为|
|---|---|---|
|`REP_PROBE_DONE`|群代表节点探测完成|从候选群中选出最优群推荐给 NDS|
|`MEMBER_PROBE_DONE`|目标群成员探测完成|评估是否满足入群条件|
|`CAPABILITY_UPDATE`|收到 TLV 1187 能力更新|重新评估受影响节点的分群关系|
|`PERIODIC_SYNC`|定时同步周期到达|全量刷新分群评估|
|`NODE_CHANGE`|节点加入/离开/失效|更新分群评估|


**全局视图 `midr_global_view` 结构**：


|字段|类型|含义|
|---|---|---|
|`nodes`|`list of node_entry`|全部已知节点|
|`links`|`list of link_entry`|全部已探测链路（含短期 + 长期质量数据）|
|`groups`|`map<group_id, list of node_id>`|当前分群映射|


**节点条目 `node_entry`**：


|字段|类型|含义|
|---|---|---|
|`node_id`|`struct prefix`|节点 IP 地址|
|`group_id`|`uint32_t`|当前所属 group（0 = 未分群）|
|`capabilities`|`uint32_t`|节点能力位图|
|`seqno`|`uint64_t`|能力宣告的最新序列号|
|`last_seen`|`time_t`|最后保活时间|
|`is_group_rep`|`bool`|是否为群代表节点|


**链路条目 `link_entry`**：


|字段|类型|含义|
|---|---|---|
|`remote_node_id`|`struct prefix`|对端节点 IP|
|`status`|`enum { UP, DEGRADED, DOWN }`|链路活跃状态|
|`short_term`|`struct link_metrics`|短期链路指标（秒级）|
|`long_term`|`struct link_metrics`|长期链路指标（天/周级）|


**`link_metrics` 结构**：


|字段|类型|含义|
|---|---|---|
|`rtt_us`|`uint32_t`|RTT（微秒），EMA 平滑值|
|`rtt_min_us`|`uint32_t`|观测窗口内最小 RTT|
|`rtt_max_us`|`uint32_t`|观测窗口内最大 RTT|
|`loss_rate`|`double`|丢包率（0.0~1.0）|
|`bw_score`|`uint32_t`|带宽分数|


**分群模块使用方式**：

- 入群评估：长期 RTT < 20ms 且 loss_rate 低于阈值，与同群 ≥5 节点满足条件

- 留群评估：长期 RTT < 40ms，同群 ≥3 节点满足条件

- 退群触发：长期性能持续低于留群门槛超过 1 小时

---


### **I-5：性能测量 → 邻居发现与选择（短期 + 长期链路状态）**


性能测量模块维护每条链路的短期和长期两套状态，周期性地一并反馈给邻居发现与选择模块。邻居发现与选择模块据此维护邻居质量全图。


**活跃状态**：


|字段|类型|含义|
|---|---|---|
|`node_id`|`struct prefix`|被探测节点 IP|
|`status`|`enum { UP, DEGRADED, DOWN }`|探测状态|
|`consecutive_failures`|`uint32_t`|连续探测失败次数|
|`last_probe_time`|`time_t`|最近一次探测时间|


**状态定义**：

- `UP`：探测正常响应

- `DEGRADED`：连续 3 次探测失败，已进入快速探测模式（200ms 周期）

- `DOWN`：快速探测模式下仍持续失败

**短期链路指标**（秒级，每次探测周期刷新）：


|字段|类型|含义|
|---|---|---|
|`rtt_us`|`uint32_t`|当前 RTT（微秒），EMA 平滑值|
|`rtt_min_us`|`uint32_t`|观测窗口内最小 RTT|
|`rtt_max_us`|`uint32_t`|观测窗口内最大 RTT|
|`loss_rate`|`double`|近 100 样本丢包率（0.0~1.0）|
|`bw_score`|`uint32_t`|带宽分数 = sqrt(1.5)/(rtt × sqrt(p)) × 1000|
|`measurement_window`|`uint32_t`|当前有效样本数|


**长期链路指标**（天/周级 EMA，用于分群决策）：


|字段|类型|含义|
|---|---|---|
|`rtt_us`|`uint32_t`|长期 RTT（微秒），天/周级 EMA|
|`loss_rate`|`double`|长期丢包率|
|`bw_score`|`uint32_t`|长期带宽分数|


**时间尺度说明**：短期指标实时更新，反映链路瞬态质量，供路由决策使用；长期指标使用天/周级 EMA 平滑，抑制短期波动，供分群决策使用。两套指标由性能测量模块独立维护。


**邻居发现与选择模块的维护对象 — 邻居质量全图**：


|全图元素|说明|
|---|---|
|节点集合|全部已知节点的 IP、能力、活跃状态|
|邻居连接|与本节点建立了探测关系的节点列表|
|每条链路的短期指标|实时 RTT、丢包率、带宽分数（来自本接口短期部分）|
|每条链路的长期指标|天/周级 EMA 的 RTT、丢包率、带宽分数（来自本接口长期部分）|
|每条链路的状态|UP / DEGRADED / DOWN（来自本接口活跃状态）|
|节点所属 group|来自 I-7 分群决策结果|


**触发行为**：

- 活跃状态进入 `DOWN` → 邻居发现与选择模块主动询问其他邻居确认该节点是否失效

- 链路指标更新 → 更新邻居质量全图中对应条目；当链路状态收集充裕时，通过 I-3 将全局视图通告分群模块

---


### **I-7：节点分群 → 邻居发现与选择（分群推荐与决策）**


分群模块接收 I-3 全局视图后，做出分群推荐或决策，通知邻居发现与选择模块执行相应操作。


|字段|类型|含义|
|---|---|---|
|`decision_type`|`enum { RECOMMEND, JOIN, LEAVE, SPLIT, CREATE }`|决策类型|
|`new_group_id`|`uint32_t`|目标 group 编号|
|`old_group_id`|`uint32_t`|原来的 group 编号（0 表示首次分群）|
|`recommended_rep`|`struct prefix`|推荐的群代表节点 IP（仅 RECOMMEND 时有效）|
|`evidence`|`list of node_evidence`|决策依据（哪些节点、什么性能指标支撑此决策）|


**决策类型说明**：


|类型|触发条件|NDS 响应行为|
|---|---|---|
|`RECOMMEND`|I-3 trigger=REP_PROBE_DONE，群代表探测完成|NDS 从推荐代表的群获取成员列表，通过 I-1 启动成员探测|
|`JOIN`|I-3 trigger=MEMBER_PROBE_DONE，入群条件满足|NDS 更新 group-id，通告 TLV 1185 Update|
|`LEAVE`|长期性能持续低于留群门槛超过 1 小时|NDS 撤销旧 group-id 通告，通过 I-2 停止相关探测|
|`SPLIT`|群内节点数超过上限|NDS 通告分裂后的 TLV 1185 Update|
|`CREATE`|所有候选群均不满足入群条件|NDS 分配新 Group ID，通告 TLV 1185 Update|


**触发行为**：邻居发现与选择模块根据 decision_type 执行对应操作：RECOMMEND 时向推荐群代表请求成员列表并通过 I-1 启动探测；JOIN/LEAVE/SPLIT/CREATE 时更新邻居质量全图中的分群信息，构造携带 TLV 1185 的 BGP-LS Node NLRI Update 消息通告全网。


---


### **1.1 内部数据流总结 — 新节点上线流程**


新节点上线时，从引导节点或手动配置得知一个群代表列表（列表中每个节点分别属于不同的群），随后按以下流程完成邻居发现与分群：


```mermaid
sequenceDiagram
    participant BOOT as 引导节点/配置
    participant NDS as 邻居发现与选择
    participant PM as 性能测量
    participant CL as 节点分群

    Note over NDS: 新节点上线
    BOOT->>NDS: 获取群代表列表 (Rep₁…Repₙ)
    NDS->>PM: I-1 对所有群代表启动探测
    PM->>PM: UDP 探测各群代表

    loop 持续探测群代表
        PM->>NDS: I-5 短期 + 长期链路状态
    end

    NDS->>CL: I-3 全局视图 (trigger: REP_PROBE_DONE)
    Note over CL: 选出性能最优群代表 Rep_best
    CL->>NDS: I-7 推荐 Rep_best (RECOMMEND)

    NDS->>NDS: 从 Rep_best 请求该群全部成员列表
    NDS->>PM: I-1 对群内所有成员启动探测
    PM->>PM: UDP 探测群内全部节点

    loop 持续探测群内成员
        PM->>NDS: I-5 短期 + 长期链路状态
    end

    NDS->>CL: I-3 全局视图 (trigger: MEMBER_PROBE_DONE)

    alt 与群内 ≥5 节点满足高性能条件
        Note over CL: 入群条件满足
        CL->>NDS: I-7 分群决策 (JOIN, group-id)
        NDS->>NDS: 更新邻居质量全图
        NDS->>NDS: 通告 TLV 1185 Update
    else 不满足 ≥5 节点条件
        NDS->>NDS: 尝试次优群代表 Rep₂
        Note over NDS: 重复上述探测流程
    else 所有群均不满足
        Note over CL: 自建新群
        CL->>NDS: I-7 分群决策 (CREATE, 新 Group ID)
        NDS->>NDS: 通告 TLV 1185 Update
    end

    Note over NDS,CL: 群规模上限检查
    alt 群内节点数超过上限
        CL->>NDS: I-7 分群决策 (SPLIT)
        NDS->>NDS: 通告分裂后的 TLV 1185 Update
    end
```


**关键步骤说明**：


1. **获取群代表列表**：新节点通过引导节点或手动配置获得一份群代表列表，每个代表节点属于不同的群

2. **探测群代表**：NDS 通过 I-1 通知 PM 对所有群代表启动性能探测，PM 通过 I-5 反馈短期和长期链路状态

3. **通告全局视图**：NDS 将包含群代表探测结果的全局视图通过 I-3 通告给 CL（trigger: REP_PROBE_DONE）

4. **推荐最优群**：CL 根据全局视图中的链路质量，选出性能最好的群代表（Rep_best），通过 I-7 推荐（RECOMMEND）

5. **获取群成员列表**：NDS 从 Rep_best 请求该群的完整成员列表

6. **逐个探测群成员**：NDS 通过 I-1 对群内所有成员启动探测，PM 通过 I-5 反馈链路状态

7. **通告探测结果**：NDS 将包含群成员探测结果的全局视图通过 I-3 通告给 CL（trigger: MEMBER_PROBE_DONE）

8. **入群判定**：若与该群内 ≥5 个节点均有高性能链路（长期 RTT < 20ms），CL 通过 I-7 决定加入（JOIN）

9. **回退机制**：不满足条件时尝试次优群代表，重复步骤 5-7

10. **自建新群**：若所有群均不满足，CL 通过 I-7 决定自建（CREATE），分配新 Group ID

11. **群分裂**：任何群的节点数超过上限时，CL 通过 I-7 决定分裂（SPLIT）


---


## **第二部分：邻居关系构建 → 后续阶段的接口**


### **2.0 Stage 间关系总览**


Stage 1 到 Stage 2 的接口统一由邻居发现与选择模块输出。性能测量和分群模块的产出通过内部接口（I-5、I-7）汇入邻居发现与选择模块，由其整合为一张完整的邻居质量全图后统一传递给后续阶段。


```mermaid
graph TB
    subgraph Stage1["Stage 1: 邻居关系构建"]
        NDS["邻居发现与选择"]
        PM["性能测量"]
        CL["节点分群"]
    end

    PM -->|"I-5: 短期+长期链路状态"| NDS
    CL -->|"I-7: 分群推荐与决策"| NDS

    NDS -->|"E-1: 提取短期指标<br/>TLV 编码写入"| BGP_LS["BGP-LS 数据库"]
    BGP_LS -->|"bgp_ls_register() 回调"| S2["Stage 2"]
```


---


### **E-1：邻居发现与选择 → BGP-LS 数据库（全局视图输出）**


E-1 与 I-3 共享同一数据源——NDS 维护的 `midr_global_view`（定义见 I-3）。当 NDS 更新全局视图后，同时触发两个出口：


- **I-3**：将完整的 `midr_global_view`（含短期 + 长期指标）直接推送给分群模块

- **E-1**：从 `midr_global_view` 中提取短期指标，按 BGP-LS TLV 编码写入 BGP-LS 数据库


Stage 2 通过 `bgp_ls_register()` 注册回调，在 BGP-LS 数据库变更时自动获得通知，无需 NDS 直接调用。


**与 I-3 的区别**：


||I-3|E-1|
|---|---|---|
|传输方式|进程内直接调用|写入 BGP-LS 数据库，被动通知|
|指标范围|短期 + 长期|仅短期|
|数据格式|内部结构体|BGP-LS NLRI + TLV 编码|


**从全局视图到 TLV 的编码映射**：


|`midr_global_view` 来源|提取方式|TLV 编码|
|---|---|---|
|`link_entry.short_term.rtt_us`|÷ 2000 → 单向时延 (μs)|TLV 1114 (uint32)|
|`link_entry.short_term.rtt_min/max_us`|直接取值|TLV 1115 (2×uint32)|
|`link_entry.short_term.loss_rate`|÷ LOSS_PRECISION (0.000003)|TLV 1117 (uint32)|
|`link_entry.short_term.bw_score`|直接取值|TLV 1186 (uint32)|
|递增序列号|每次 E-1 输出 +1|TLV 1186 (uint32, seqno)|
|`node_entry.group_id`|直接取值|TLV 1185（Node NLRI 附加）|
|`node_entry.capabilities`|直接取值|TLV 1187（Node NLRI 附加）|
|节点可达前缀|从 BGP-LS Prefix NLRI 获取|Prefix NLRI|


---


### **2.1 Stage 间数据流**


```mermaid
sequenceDiagram
    participant PM as 性能测量
    participant NDS as 邻居发现与选择
    participant CL as 节点分群
    participant BGP_LS as BGP-LS 数据库

    loop 每个探测周期
        PM->>NDS: I-5 短期 + 长期链路状态
        NDS->>NDS: 更新 midr_global_view
    end

    Note over NDS,BGP_LS: 全局视图更新后，同时触发 I-3 和 E-1

    NDS->>CL: I-3 全局视图通告
    NDS->>BGP_LS: E-1 提取短期指标，TLV 编码写入

    Note over CL: 分群评估
    CL->>NDS: I-7 分群推荐与决策
    NDS->>BGP_LS: E-1 更新分群映射 (TLV 1185)

    Note over NDS,BGP_LS: 运行阶段持续增量更新
    NDS->>BGP_LS: E-1 性能数据增量写入
```


---


## **第三部分：接口汇总表**


### **3.1 Stage 1 内部接口**


|编号|方向|接口名称|触发条件|数据量级|
|---|---|---|---|---|
|I-1|邻居发现与选择 → 性能测量|节点发现通知|新节点加入或群成员探测|单条/事件驱动|
|I-2|邻居发现与选择 → 性能测量|停止探测通知|节点失效或分群变更|单条/事件驱动|
|I-3|邻居发现与选择 → 分群|全局视图通告|链路状态充裕或事件触发|全量/事件驱动|
|I-5|性能测量 → 邻居发现与选择|短期 + 长期链路状态|每个探测周期|单条/周期推送|
|I-7|分群 → 邻居发现与选择|分群推荐与决策|分群评估完成|单条/事件驱动|


### **3.2 Stage 间接口**


|编号|方向|接口名称|触发条件|数据特征|
|---|---|---|---|---|
|E-1|邻居发现与选择 → BGP-LS 数据库|全局视图输出（短期指标 + TLV 编码）|全局视图更新|提取自 I-3 的 midr_global_view|


---


## **第四部分：关键设计决策**


### **4.1 数据一致性**


- **邻居质量全图统一出口**：所有数据（节点、链路、分群）汇聚到邻居发现与选择模块，由其统一输出，避免 Stage 2 与多个模块直接交互

- **性能数据双时间尺度**：性能测量模块独立维护短期（秒级）和长期（天/周级）两套指标，短期供路由决策，长期通过 I-3 全局视图传递给分群模块供分群决策，两套值互不影响

- **序列号保护**：TLV 1186（perf_seqno）和 TLV 1187（cap_seqno）均使用递增序列号防止乱序更新


### **4.2 事件驱动 vs 轮询**


|接口|方式|原因|
|---|---|---|
|I-1, I-2|事件驱动|节点增删和探测调整频率低，事件驱动更高效|
|I-3|事件驱动|链路状态充裕或事件触发时推送全局视图|
|I-5|周期推送|性能测量本身是周期性的，随探测周期推送短期+长期指标|
|I-7|事件驱动|分群评估完成后推送推荐或决策|
|E-1|与 I-3 同步触发|全局视图更新时同时写入 BGP-LS 数据库|


### **4.3 与 FRR BGP-LS 的对接方式**


邻居发现与选择模块作为 Stage 1 的唯一对外出口，将 `midr_global_view` 中的短期指标按 TLV 编码写入 BGP-LS 数据库。分群模块和性能测量模块的产出通过 I-5 和 I-7 汇入 NDS，不直接与 BGP-LS 交互。


```mermaid
graph LR
    subgraph "Stage 1 内部"
        PM["性能测量"] -->|"I-5: 短期+长期链路状态"| NDS["邻居发现与选择"]
        CL["节点分群"] -->|"I-7: 分群推荐与决策"| NDS
        NDS --> BGP_LS["BGP-LS 接口层"]
    end

    BGP_LS -->|"Node NLRI + TLV 1185/1187"| BGP["BGP 协议层"]
    BGP_LS -->|"Link NLRI + TLV 1114/1117/1186"| BGP
    BGP -->|"BGP Update"| PEERS["远端 MIDR 节点"]
```


- **Node NLRI**：承载节点信息，附加 TLV 1185（group-id）和 TLV 1187（能力）

- **Link NLRI**：承载链路信息，附加 TLV 1114（delay）、TLV 1117（loss）、TLV 1186（bw_score + seqno）

- **Prefix NLRI**：承载节点可达前缀


