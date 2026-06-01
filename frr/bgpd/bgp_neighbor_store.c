/* ===== bgpd/bgp_neighbor_store.c ===== */

#include "bgp_neighbor_store.h"
#include <sqlite3.h>
#include <stdio.h>
#include <string.h>

/* 数据库文件路径 */
#define BGP_NEIGHBOR_DB_PATH "/var/run/frr/bgp_neighbor.db"

/* self capability 的 owner 标识 */
#define FRR_SELF_OWNER "self"

/* 当前 schema 版本，每次改表结构时递增 */
#define BGP_NEIGHBOR_SCHEMA_VERSION 1

/* 全局数据库句柄，仅本文件内使用 */
static sqlite3 *g_db = NULL;

/* 节点自身信息的内存副本 */
static struct frr_self_info g_self_info;
static int g_self_initialized = 0;

/* ------------------------------------------------------------------ */
/* schema 版本管理                                                      */
/* ------------------------------------------------------------------ */

static int schema_get_version(void)
{
    sqlite3_stmt *stmt;
    int version = 0;

    int rc = sqlite3_prepare_v2(g_db,
        "SELECT version FROM frr_schema_version LIMIT 1;",
        -1, &stmt, NULL);
    if (rc != SQLITE_OK)
        return 0;

    if (sqlite3_step(stmt) == SQLITE_ROW)
        version = sqlite3_column_int(stmt, 0);

    sqlite3_finalize(stmt);
    return version;
}

static int schema_set_version(int version)
{
    char sql[128];
    snprintf(sql, sizeof(sql),
        "DELETE FROM frr_schema_version;"
        "INSERT INTO frr_schema_version (version) VALUES (%d);",
        version);
    return sqlite3_exec(g_db, sql, NULL, NULL, NULL);
}

/* ------------------------------------------------------------------ */
/* 建表                                                                 */
/* ------------------------------------------------------------------ */

static int create_tables(void)
{
    const char *sql =
        /* schema 版本表 */
        "CREATE TABLE IF NOT EXISTS frr_schema_version ("
        "    version  INTEGER NOT NULL"
        ");"

        /* 节点自身信息，全局只有一行 */
        "CREATE TABLE IF NOT EXISTS frr_self ("
        "    ip          TEXT NOT NULL,"
        "    group_id    INTEGER,"   /* 待定 */
        "    max_peers   INTEGER,"
        "    flags       INTEGER,"   /* 待定 */
        "    as_number   INTEGER"    /* 待定 */
        ");"

        /* 邻居列表，frr_link_perf 字段内联 */
        "CREATE TABLE IF NOT EXISTS frr_peer ("
        "    peer_ip        TEXT PRIMARY KEY,"
        "    peer_as        INTEGER,"
        "    group_id       INTEGER,"  /* 待定 */
        "    status         INTEGER,"
        "    last_seen      INTEGER,"
        "    last_cap_seq   INTEGER,"
        "    latency_ms     REAL,"
        "    bandwidth_mbps REAL,"
        "    loss_rate      REAL,"
        "    measured_at    INTEGER"
        ");"

        /* 能力列表，self 和 peer 共用，owner = peer_ip 或 "self" */
        "CREATE TABLE IF NOT EXISTS frr_capability ("
        "    owner  TEXT NOT NULL,"
        "    name   TEXT NOT NULL,"
        "    value  TEXT,"
        "    type   INTEGER,"
        "    PRIMARY KEY (owner, name)"
        ");";

    char *errmsg = NULL;
    int rc = sqlite3_exec(g_db, sql, NULL, NULL, &errmsg);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "bgp_neighbor_store: create tables failed: %s\n",
                errmsg);
        sqlite3_free(errmsg);
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* schema 迁移                                                          */
/* ------------------------------------------------------------------ */

static int run_migrations(void)
{
    int version = schema_get_version();

    /*
     * 每个 if 块对应一次 schema 变更。
     * 后续加字段时在这里追加，不要修改已有块。
     * 示例：
     *   if (version < 2) {
     *       sqlite3_exec(g_db,
     *           "ALTER TABLE frr_peer ADD COLUMN jitter_ms REAL DEFAULT 0;",
     *           NULL, NULL, NULL);
     *       version = 2;
     *   }
     */

    if (version == 0) {
        /* 首次创建，无需迁移，直接写入版本号 */
        schema_set_version(BGP_NEIGHBOR_SCHEMA_VERSION);
    }

    return 0;
}

/* ------------------------------------------------------------------ */
/* 公开接口                                                             */
/* ------------------------------------------------------------------ */

/*
 * bgp_neighbor_store_init - 打开数据库，建表，执行迁移
 * 已打开则直接返回成功，返回 0 成功，-1 失败
 */
int bgp_neighbor_store_init(void)
{
    if (g_db)
        return 0;

    int rc = sqlite3_open(BGP_NEIGHBOR_DB_PATH, &g_db);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "bgp_neighbor_store: open db failed: %s\n",
                sqlite3_errmsg(g_db));
        sqlite3_close(g_db);
        g_db = NULL;
        return -1;
    }

    if (create_tables() != 0) {
        sqlite3_close(g_db);
        g_db = NULL;
        return -1;
    }

    if (run_migrations() != 0) {
        sqlite3_close(g_db);
        g_db = NULL;
        return -1;
    }

    return 0;
}

/*
 * bgp_neighbor_store_init_self - 写入本节点自身信息
 *
 * 从 VTY 命令处理函数调用，此时 router-id 和 AS 已经确定。
 * 同时更新数据库和内存副本。
 * 返回 0 成功，-1 失败
 */
int bgp_neighbor_store_init_self(const char *ip, uint32_t as_number,
                                 int max_peers)
{
    if (!g_db)
        return -1;

    sqlite3_stmt *stmt;
    int rc;

    /* 清除旧数据，保证 frr_self 只有一行 */
    rc = sqlite3_exec(g_db, "DELETE FROM frr_self;", NULL, NULL, NULL);
    if (rc != SQLITE_OK)
        return -1;

    rc = sqlite3_prepare_v2(g_db,
        "INSERT INTO frr_self (ip, group_id, max_peers, flags, as_number)"
        " VALUES (?, 0, ?, 0, ?);",
        -1, &stmt, NULL);
    if (rc != SQLITE_OK)
        return -1;

    sqlite3_bind_text(stmt, 1, ip, -1, SQLITE_STATIC);
    sqlite3_bind_int(stmt,  2, max_peers);
    sqlite3_bind_int(stmt,  3, (int)as_number);

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE)
        return -1;

    /* 同步内存副本 */
    memset(&g_self_info, 0, sizeof(g_self_info));
    strncpy(g_self_info.ip, ip, sizeof(g_self_info.ip) - 1);
    g_self_info.as_number  = as_number;
    g_self_info.max_peers  = max_peers;
    g_self_info.group_id   = 0;
    g_self_info.flags      = 0;
    g_self_info.caps       = NULL;
    g_self_info.cap_count  = 0;
    g_self_initialized     = 1;

    return 0;
}

/*
 * bgp_neighbor_store_get_self - 返回内存中的自身信息
 * 未初始化时返回 NULL
 */
const struct frr_self_info *bgp_neighbor_store_get_self(void)
{
    return g_self_initialized ? &g_self_info : NULL;
}

/*
 * bgp_neighbor_store_close - 关闭数据库
 */
void bgp_neighbor_store_close(void)
{
    if (g_db) {
        sqlite3_close(g_db);
        g_db = NULL;
    }
    g_self_initialized = 0;
}