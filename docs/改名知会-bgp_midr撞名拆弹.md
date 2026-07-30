# 改名知会：`bgp_midr*` 与第二组撞名拆弹（对接分支 `group2-integration`）

> 2026-07-30 · 第一组 · 对接第二组 7-24《邻居关系构建-链路状态传播接口》轮 0
> **给同队看的**（wlk / CL owner / PM owner）。第二组不需要看这份——改名纯属我方内部动作，他们收 PR 时自然看到新文件名。

## 一句话

为了让第二组的 `bgpd/bgp_midr.h` 能**原名**进我们的树，我方把撞名的文件与符号统一加了 `_nds` 前缀。**只在 `group2-integration` 分支上改，master 未动。** 你在途分支若碰过下列文件，合并时会撞 rename 冲突——下面给了一条 sed 对齐命令。

## 为什么必须改

第二组分支 `feat/pc-ls-propagation`（@`c344e40ba1`）基于原版 FRR 独立演进，也起名 `bgp_midr*`。两边合进同一棵树时**同名不同物**，逐层撞：

| 层 | 撞的东西 | 他们的位置 |
|---|---|---|
| 文件名 | `bgp_midr.c` / `bgp_midr.h` / `bgp_midr_vty.c` / `bgp_midr_vty.h` | 他们 = context/接口实现 + 他们的 show 命令 |
| 结构体+成员 | `struct bgp_midr` / `bgp->midr_info` | `bgpd.h:842`，定义在 `bgp_midr_private.h:33` |
| 生命周期函数 | `bgp_midr_init` / `bgp_midr_finish` / `bgp_midr_vty_init` | `bgpd.c:3940 / 4762 / 9385`（挂接点位置都和我们一样） |
| include guard 宏 | `_FRR_BGP_MIDR_H` / `_FRR_BGP_MIDR_VTY_H` | 两边一字不差 |
| 业务结构体 | `struct midr_link_metrics` | 他们 `bgp_midr.h:68`（含 `has_*` 标志位 + ppm/kbps 字段），我方是 rtt/loss_rate/bw_score |

后两层是本轮实做时才发现的（评审阶段只盘到前三层）：guard 宏不改的话，两份 `bgp_midr.h` 会互相静默抑制——谁先被 include 谁生效，另一份变成空文件，编译报"某某未声明"却查不出原因；`struct midr_link_metrics` 不改则任何同时 include 两份头文件的 .c 直接重定义报错，而单位换算天生就得同时用两边的类型。

**为什么改我们的、不改他们的**：改熟悉的代码风险低；他们分支挂着多轮 QA 提交动不得；且我方改完后，他们的头文件能原名拷入，以后同步他们的更新零摩擦。（评审已拍板。）

## 改了什么

**文件（4 个 `git mv`）**

| before | after |
|---|---|
| `bgpd/bgp_midr.c` | `bgpd/bgp_midr_nds.c` |
| `bgpd/bgp_midr.h` | `bgpd/bgp_midr_nds.h` |
| `bgpd/bgp_midr_vty.c` | `bgpd/bgp_midr_nds_vty.c` |
| `bgpd/bgp_midr_vty.h` | `bgpd/bgp_midr_nds_vty.h` |

**符号（全树机械替换，不改任何逻辑）**

| before | after | 处数 |
|---|---|---|
| `struct bgp_midr` | `struct bgp_midr_nds` | 72 |
| `bgp->midr_info` | `bgp->midr_nds_info` | 172 |
| `bgp_midr_init` | `bgp_midr_nds_init` | 6 |
| `bgp_midr_finish` | `bgp_midr_nds_finish` | 4 |
| `bgp_midr_vty_init` | `bgp_midr_nds_vty_init` | 3 |
| `_FRR_BGP_MIDR_H` | `_FRR_BGP_MIDR_NDS_H` | 3 |
| `_FRR_BGP_MIDR_VTY_H` | `_FRR_BGP_MIDR_NDS_VTY_H` | 3 |
| `struct midr_link_metrics` | `struct midr_nds_link_metrics` | 16 |

外加 `#include` 路径、`bgpd/subdir.am` 两处登记、注释里的文件名引用。改动 245 增 / 245 删，完全对称。

**没改的**：CLI 命令字符串一个没动（`show midr nodes` 等照旧；他们的是 `show midr topology nodes` / `show midr lsdb summary`，本来就不撞）；`DEFINE_MTYPE_STATIC(BGPD, BGP_MIDR, ...)` 未改——它是文件静态符号，两边并存不构成链接冲突。

## 涉及谁的文件

- **PM**（`bgp_midr_pm.{c,h}`）：`#include` 行、`struct bgp_midr` 类型引用、`bgp->midr_info` 引用、`struct midr_link_metrics` 类型引用被扫到，**纯机械行，逻辑零改动**。
- **CL**（`bgp_midr_cl.{c,h}`）：同上。
- **ctrl**（`bgp_midr_ctrl.{c,h}` / `bgp_midr_ctrl_tcp.c`）：同上。
- **wlk 的 ASN 工具箱**（`midr_ip2asn.*` / `midr_tier1.*` / `midr_trace_*`）：**完全不涉及**——那套是 `midr_*` 平行命名空间，不挂 `bgp->midr_info`、不用 `struct bgp_midr`。一行都没被改到。

## 你的在途分支怎么对齐

若你有基于 master 的在途改动碰过上述文件，**先把自己的活提交/暂存好**，再在你分支上跑同一套替换，之后 merge 就不会撞 rename 冲突：

```bash
cd <你的 frr>/bgpd

# 1) 文件改名（若你的分支里这些文件还在）
for p in "bgp_midr.c bgp_midr_nds.c" \
         "bgp_midr.h bgp_midr_nds.h" \
         "bgp_midr_vty.c bgp_midr_nds_vty.c" \
         "bgp_midr_vty.h bgp_midr_nds_vty.h"; do
    set -- $p; [ -f "$1" ] && git mv "$1" "$2"
done

# 2) 符号替换（*.c *.h subdir.am；已存在第二组 bgp_midr.h 时务必排除它）
for f in $(ls *.c *.h 2>/dev/null | grep -v '^bgp_midr\.h$') subdir.am; do
  sed -i -E \
   -e 's/\bbgp_midr_vty\.h\b/bgp_midr_nds_vty.h/g' \
   -e 's/\bbgp_midr_vty\.c\b/bgp_midr_nds_vty.c/g' \
   -e 's/\bbgp_midr\.h\b/bgp_midr_nds.h/g' \
   -e 's/\bbgp_midr\.c\b/bgp_midr_nds.c/g' \
   -e 's/\bstruct bgp_midr\b/struct bgp_midr_nds/g' \
   -e 's/\bbgp_midr->/bgp_midr_nds->/g' \
   -e 's/\bmidr_info\b/midr_nds_info/g' \
   -e 's/\bbgp_midr_init\b/bgp_midr_nds_init/g' \
   -e 's/\bbgp_midr_finish\b/bgp_midr_nds_finish/g' \
   -e 's/\bbgp_midr_vty_init\b/bgp_midr_nds_vty_init/g' \
   -e 's/\b_FRR_BGP_MIDR_VTY_H\b/_FRR_BGP_MIDR_NDS_VTY_H/g' \
   -e 's/\b_FRR_BGP_MIDR_H\b/_FRR_BGP_MIDR_NDS_H/g' \
   -e 's/\bstruct midr_link_metrics\b/struct midr_nds_link_metrics/g' \
   "$f"
done

# 3) 残留自查（应无输出）+ 重编
grep -rIn 'struct bgp_midr\b\|\bmidr_info\b\|\bbgp_midr_init\b\|\bbgp_midr_finish\b\|\bbgp_midr_vty_init\b' \
     --include=*.c --include=*.h . | grep -v '^\./bgp_midr\.h:'
cd .. && make -j$(nproc) bgpd/bgpd
```

⚠ 两个注意点：
1. 第 2 步的 `grep -v '^bgp_midr\.h$'` 是**必须的**——那是第二组的头文件（若你的分支已经拷了），要保持与他们逐字节一致，不能被 sed 改。
2. 手上没有 in-flight 改动的话什么都不用做：直接从 `group2-integration` 拉新代码即可。

## 今后的命名约定

新增函数继续用 `midr_nds_<层>_` 前缀（如 `midr_nds_ctrl_setup_overlay_peer`），文件用 `bgp_midr_nds_*`。这样即使第二组将来再加 `bgp_midr_*` 文件也不会二次撞车。旧函数不批量改。

## 同轮一起进来的新文件（供了解，不需要你动）

| 文件 | 是什么 | 寿命 |
|---|---|---|
| `bgpd/bgp_midr.h` | 第二组接口头文件，**原名原字节**拷自他们 @`c344e40ba1`，顶部有溯源注释块。**不要手改**，同步他们更新时整份重拷 | 长期 |
| `bgpd/bgp_midr_nds_facts.{c,h}` | 我方本地事实表（node×1 + 出向 link 表 + 每对象 version）+ 单位换算 + `link_id` 单一出口 | 长期 |
| `bgpd/bgp_midr_group2_shim.c` | 第二组接口的假实现（垫片），让我方调用侧不等他们也能编能跑 | **临时**，轮 4 联调时整份删除、换他们的实现 |

轮 0 三个新文件都还没有调用方，行为与 master 完全一致。
