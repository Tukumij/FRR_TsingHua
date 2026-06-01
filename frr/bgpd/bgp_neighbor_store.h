/* ===== bgp_neighbor_store.h ===== */

#ifndef BGP_NEIGHBOR_STORE_H
#define BGP_NEIGHBOR_STORE_H

#include <time.h>
#include <stdint.h>

/*
 * 能力类型
 * 静态能力：启动后基本不变，启动时检测一次
 * 动态能力：运行期间可能发生变化，需周期性检测
 * 待定：是否保留此区分，讨论后确认
 */
typedef enum {
    CAP_STATIC = 0,  /* 静态能力 */
    CAP_DYNAMIC      /* 动态能力 */
} cap_type_t;

/*
 * 单条能力记录
 * 用于描述节点自身能力或邻居能力
 */
struct frr_capability {
    char       name[64];   /* 能力名称，如 "SRv6" */
    char       value[128]; /* 能力值，统一用字符串存储，
                              布尔值存 "true"/"false"，
                              数值存对应字符串如 "10" */
    cap_type_t type;       /* 静态或动态，待定 */
};

/*
 * 链路性能数据
 * 由测量组负责填充，字段待测量组确认
 */
struct frr_link_perf {
    double latency_ms;      /* 时延，单位毫秒 */
    double bandwidth_mbps;  /* 带宽，单位 Mbps */
    double loss_rate;       /* 丢包率，0.0~1.0 */
    time_t measured_at;     /* 上次测量的 Unix 时间戳 */
};

/*
 * 邻居节点状态
 * UNKNOWN:      初始状态或重启后未确认
 * ESTABLISHED:  BGP session 正常建立
 * SUSPECTED:    超过阈值未收到消息，疑似下线，等待确认
 * DOWN:         已确认下线
 */
typedef enum {
    PEER_STATUS_UNKNOWN = 0,
    PEER_STATUS_ESTABLISHED,
    PEER_STATUS_SUSPECTED,
    PEER_STATUS_DOWN
} peer_status_t;

/*
 * 邻居节点元数据
 * 存储单个邻居的连接信息、状态、能力和链路性能
 */
struct frr_peer_meta {
    char         peer_ip[46];  /* 邻居 IP 地址，
                                  待定：是否保留 IPv6 支持，讨论后确认 */
    uint32_t     peer_as;      /* 邻居 AS 号 */
    uint32_t     group_id;     /* 邻居所属群号，
                                  待定：邻居关系是否跨群，讨论后确认 */
    peer_status_t status;      /* 当前连接状态 */
    time_t       last_seen;    /* 上次收到邻居任意消息的 Unix 时间戳，
                                  用于保活判断和 SUSPECTED 状态触发 */
    uint32_t     last_cap_seq; /* 上次收到的能力宣告消息序号，
                                  防止旧消息覆盖新消息 */
    struct frr_link_perf perf; /* 到该邻居的链路性能数据 */
    struct frr_capability *caps; /* 该邻居的能力列表 */
    int          cap_count;    /* 能力列表长度 */
};

/*
 * 节点自身信息
 * 全局唯一，数据库中只存一行
 */
struct frr_self_info {
    char     ip[46];       /* 本节点 IP 地址，
                              待定：是否保留 IPv6 支持，讨论后确认 */
    uint32_t group_id;     /* 本节点所属群号 */
    int      max_peers;    /* 允许建立的最大邻居数 */
    uint32_t flags;        /* 标志位，位掩码形式，
                              待定：具体含义讨论后确认 */
    uint32_t as_number;    /* 本节点 AS 号，
                              待定：是否保留，讨论后确认 */
    struct frr_capability *caps; /* 本节点能力列表 */
    int      cap_count;    /* 能力列表长度 */
};


/*
 * 节点完整状态，整合自身信息与邻居列表
 * 内存中的顶层数据结构，不直接对应数据库表
 * 运行时使用，方便传参和统一访问
 */
struct frr_node_store {
    struct frr_self_info self;        /* 节点自身信息 */
    struct frr_peer_meta *peers;      /* 邻居列表数组 */
    int                  peer_count;  /* 当前邻居数量 */
};









/* 存储层初始化与释放 */
int  bgp_neighbor_store_init(void);
int  bgp_neighbor_store_init_self(const char *ip, uint32_t as_number,
                                  int max_peers);
const struct frr_self_info *bgp_neighbor_store_get_self(void);
void bgp_neighbor_store_close(void);

#endif /* BGP_NEIGHBOR_STORE_H */