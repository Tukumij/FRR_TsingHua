#!/bin/bash
# prep_suppress_expire.sh —— 件②（轮 4）验收专用：给 15 节点骨干台子批量关掉 expire。
#
# ⚠⚠ 临时件，**件④ 删掉 expire/keepalive 定时器之后就该删掉本脚本**。
#
# 【为什么要它】件② 删掉了我方自有的 NLRI 收发线，于是节点条目的 last_seen 只剩两个
# 刷新源：PM 探测（只覆盖邻接边）与第二组回调（事件驱动、稳态静默）。而 15s 的
# expire 定时器要到件④ 才删——中间态跑稳态会全表过期 → detach 连坐拆边 → 视图崩。
# 这不是 bug，是既定的半程状态（主文档 §8「活性语义重构」早写明"expire 须改喂
# withdraw 回调，否则迁移后 15 秒全表互相误杀"）。
#
# 【机理】`midr keepalive-suppress` 一次停两个定时器（keepalive 与 expire-check）。
# 件② 后 keepalive 定时器已空转（不再重发自身 NLRI），所以这个开关的**实际效果
# 只剩"停 expire"**，恰好对症。
#
# 【跑法】冷启动收敛之后、跑判据之前执行一次：
#     bash prep_suppress_expire.sh          # 关
#     bash prep_suppress_expire.sh --undo   # 开回来（⚠ 见下）
#
# ⚠ 本批**别 --undo**：件② 中间态下 expire 一复活就会杀表。跑完实验直接重启台子
#   恢复默认即可。`--undo` 只留给件④ 之后（那时 expire 本身已删、本脚本也该删）。
#
# 【对判据的影响 —— 结果里必须标注，别抹平】
#   · 判据 9-c「z1 条目已随 expire 清除」：件② 后它的驱动源**已经不是 expire**，而是
#     第二组的 remote_node_withdraw 回调（z1 退网 → report_node(LEAVE) → 他们传播）。
#     关掉 expire 反而让它只剩回调这一条路，是**更干净的验证**——过了就说明第二组的
#     撤销传播真的通了；没过就是那条链断了，别再怀疑是老化没到点。
#   · 判据 6「真死心清位」：已于 593591c 删除，不存在了。
#   · 判据补 2-a「死心后完整清理」：靠 5859 PEER_REQUEST 重传耗尽死心，**不依赖
#     expire**，本脚本不影响它。
#   （plan 1i 原预判"判据 6 与补 2-a 会归零"，执行时核实为不准确——见件② 执行档 §10。）

set -u
C=clab-midr-backbone
NODES="b1 b2 b3 b4 b5 r1 r2 m1a m1b m2a z1 z2"   # t1-t3 过境节点不跑 MIDR，跳过

declare -A ASN=(
    [b1]=65101 [b2]=65102 [b3]=65103 [b4]=65104 [b5]=65105
    [r1]=65111 [r2]=65121 [m1a]=65112 [m1b]=65113 [m2a]=65122
    [z1]=65191 [z2]=65192
)

CMD="midr keepalive-suppress"
ACTION="关闭 expire（件② 中间态保护）"
if [[ "${1:-}" == "--undo" ]]; then
    CMD="no midr keepalive-suppress"
    ACTION="恢复 expire ⚠ 件② 中间态下会杀表，确认你在件④ 之后再用"
fi

echo "=============================================================="
echo " $ACTION"
echo "=============================================================="
ok=0; bad=0
for n in $NODES; do
    if docker exec "$C-$n" vtysh -c "configure terminal" \
            -c "router bgp ${ASN[$n]}" -c "$CMD" >/dev/null 2>&1; then
        ok=$((ok+1))
    else
        bad=$((bad+1)); echo "  ✗ $n 下发失败"
    fi
done
echo "  下发成功 $ok / 失败 $bad"

# 核实真的生效：抽查三台的日志（该命令是 warn 级，常开可见）
echo ""
echo "[核实] 抽查 r1 / m1a / z1 的抑制日志："
for n in r1 m1a z1; do
    line=$(docker exec "$C-$n" sh -c 'tail -50 /etc/frr/logs/frr.log 2>/dev/null' \
           | grep "MIDR 保活抑制" | tail -1)
    printf "  %-4s %s\n" "$n" "${line:-（没抓到抑制日志，检查命令是否真的执行）}"
done

echo ""
echo "⚠ 跑完判据后在结果里注明：本轮 expire 为人为关闭；判据 9-c 若通过，功劳属于"
echo "  第二组的 withdraw 回调而非 expire 老化。"
[[ "$bad" -eq 0 ]]
