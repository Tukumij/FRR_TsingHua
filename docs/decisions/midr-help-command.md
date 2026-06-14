# 决策:新增 `midr help [plain]` 命令(MIDR 命令一览)

日期:2026-06-14

## 背景

MIDR 的 CLI 命令分散在 `bgp_midr_vty.c` 各 DEFUN 里:配置态 `BGP_NODE` 6 条
(`midr group-id` / `midr neighbor` / `no midr neighbor` / `midr role bootstrap` /
`no midr role bootstrap` / `midr bootstrap`),查看态 `VIEW_NODE` 3 条
(`show midr nodes` / `show midr neighbors` / `show midr join`)。缺少一个集中入口,
让人一眼看清"有哪些 MIDR 命令、各自干什么"。需求是仿照自定义脚本 `SYNLS -h` 的分组
帮助样式,加一条命令集中展示。

## 决策

### 命令形态:`midr help [plain]`,放在 `BGP_NODE`

- **不用 `-h` / `-help`**:FRR vtysh 是单词 token 解析,`-h` 这种参数风格非惯例,且会与
  vtysh 自带的 `?` / TAB 帮助机制语义冲突。改用单词 token `help`。
- **放配置态 `BGP_NODE`**:与 `midr group-id` 等配置命令同级,用户进入
  `router bgp` 后即可 `midr help`。(未选 `VIEW_NODE` 的 `show midr help`,因为帮助内容
  以配置命令为主,贴着配置态更自然。)
- **可选 token `[plain]`**:一条 DEFUN 同时提供彩色/无色两套,避免两条命令、两套文案
  重复。**默认彩色**(无 token),末位为 `plain` 时走纯文本,真正输出共用静态函数
  `bgp_midr_print_help(vty, color)`。

### 配色:默认彩色,开发期保留纯文本兜底

当前处于开发模式,两套都留着,默认走彩色:

- 彩色版(`midr help`,默认):用 ANSI 转义码给标题/分组/命令名上色(标题青色加粗、
  分组黄色加粗、命令名绿色),仿 `SYNLS -h` 观感。
- 纯文本版(`midr help plain`):仅靠缩进与分隔线分组,兼容所有终端、日志与不支持
  色彩的 pager;当默认彩色版在不支持色彩的终端/重定向下显示转义乱码时用它兜底。

将来界面定稿,可二选一(删另一分支即可,改动局限在单个输出函数)。

## 实现落点

仅改动 `frr/bgpd/bgp_midr_vty.c`:

- 新增静态函数 `bgp_midr_print_help(struct vty *vty, bool color)`,两套共用,配色码在
  `color==false` 时为空串。
- 新增 `DEFUN(midr_help, midr_help_cmd, "midr help [plain]", ...)`,调用上述函数。
- 在 `bgp_midr_vty_init()` 注册 `install_element(BGP_NODE, &midr_help_cmd)`。

无新增文件,**不需**动 `subdir.am`。新增命令后需重建 vtysh 才能在 vtysh 中识别(同
[show-midr-neighbors.md](show-midr-neighbors.md))。
