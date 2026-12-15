#!/bin/sh
set -u

ITERS=10
if [ "${1:-}" = "--iters" ] && [ -n "${2:-}" ]; then
    ITERS="$2"
fi

SLINJECT="/data/secondlook/bin/slinject"
SLFORGE="/data/secondlook/bin/slforge"
SLM_XML="/data/secondlook/slm-secondlook.xml"
REC_ABP="/data/secondlook/slr/a109l.slr"
REC_PPG="/data/secondlook/slr/a439l.slr"
REC_TRUE="/data/secondlook/slr/a161l.slr"

if [ ! -e /dev/slm_secondlook ]; then
    echo "[faults] Starting SecondLook via SLM..."
    on -T slm_t /proc/boot/slm -n /dev/slm_secondlook -r restart -R 120/min -V "$SLM_XML" > /tmp/secondlook-slm.log 2>&1 &
    waitfor /dev/slm_secondlook 10
fi

waitfor /dev/name/local/secondlook_ann 10
waitfor /dev/sl/bed4/ecg 10
waitfor /dev/sl/bed4/ppg 10
waitfor /dev/sl/bed4/abp 10

ev_header() {
    "$SLINJECT" events | head -n 1
}

get_field() {
    echo "$1" | tr ' ' '\n' | awk -F= -v k="$2" '$1==k {print $2; exit}'
}

latest_ev() {
    "$SLINJECT" events | grep '^ev ' | tail -n 1
}

find_ev_id() {
    "$SLINJECT" events | grep "^ev " | awk -v tid="id=$1" '
        { for (i=1; i<=NF; i++) if ($i==tid) line=$0 }
        END { print line }'
}

wait_verifier_up() {
    _i=0
    while [ "$_i" -lt 80 ]; do
        _h="$(ev_header)"
        if [ "$(get_field "$_h" up)" = "1" ]; then
            _pid="$(pidin -p verifier arg | awk 'NR>1 && /verifier/ {print $1; exit}')"
            if [ -n "$_pid" ]; then
                return 0
            fi
        fi
        sleep 0.2
        _i=$((_i + 1))
    done
    return 1
}

verifier_pid() {
    pidin -p verifier arg | awk 'NR>1 && /verifier/ {print $1; exit}'
}

load_all() {
    _path="$1"
    _start="$2"
    # Load auxiliary pulse channels first so they reach onset slightly ahead of ECG
    if [ -e /dev/sl/bed4/ppg ]; then
        on -T inject_t "$SLINJECT" ppg load "$_path" "$_start" >/dev/null
    fi
    if [ -e /dev/sl/bed4/abp ]; then
        on -T inject_t "$SLINJECT" abp load "$_path" "$_start" >/dev/null
    fi
    if [ -e /dev/sl/bed4/ecg ]; then
        on -T inject_t "$SLINJECT" ecg load "$_path" "$_start" >/dev/null
    fi
}

wait_alarm_inc() {
    _prev="$1"
    _i=0
    while [ "$_i" -lt 100 ]; do
        _cur="$(get_field "$(ev_header)" alarms)"
        if [ "${_cur:-0}" -gt "$_prev" ]; then
            return 0
        fi
        sleep 0.05
        _i=$((_i + 1))
    done
    return 1
}

wait_ev_after() {
    _prev_seq="$1"
    _target_id="${2:-}"
    _min_id="${3:-0}"
    _max_ticks="${4:-50}"
    _i=0
    while [ "$_i" -lt "$_max_ticks" ]; do
        _ev="$("$SLINJECT" events | grep '^ev ' | awk -v ps="$_prev_seq" -v tid="$_target_id" -v mid="$_min_id" '
            {
                seq=0; id=""; id_num=0;
                for (i=1; i<=NF; i++) {
                    if ($i ~ /^seq=/) { split($i, a, "="); seq=a[2]+0; }
                    if ($i ~ /^id=/)  { split($i, b, "="); id=b[2]; id_num=b[2]+0; }
                }
                if (seq > ps && id_num > mid && (tid == "" || id == tid)) { print $0; exit; }
            }')"
        if [ -n "$_ev" ]; then
            echo "$_ev"
            return 0
        fi
        sleep 0.2
        _i=$((_i + 1))
    done
    return 1
}

max_ev_id() {
    "$SLINJECT" events | awk '
        BEGIN { m = 0 }
        /^ev / {
            for (i=1; i<=NF; i++) {
                if ($i ~ /^id=/) { split($i, b, "="); v = b[2]+0; if (v > m) m = v; }
            }
        }
        END { print m }'
}

test_F1() {
    wait_verifier_up || return 1
    _vpid="$(verifier_pid)"
    _prev_a="$(get_field "$(ev_header)" alarms)"
    _prev_seq="$(get_field "$(latest_ev)" seq)"
    _prev_seq="${_prev_seq:-0}"
    _min_id="$(max_ev_id)"
    kill -HUP "$_vpid" || return 1
    load_all "$REC_ABP" 298.8
    wait_alarm_inc "$_prev_a" || return 1
    slay -f verifier >/dev/null 2>&1 || true
    _ev="$(wait_ev_after "$_prev_seq" "" "$_min_id" 30)" || return 1
    [ "$(get_field "$_ev" state)" = "3" ] && [ "$(get_field "$_ev" reason)" = "VERIFIER_DOWN" ]
}

test_F2() {
    wait_verifier_up || return 1
    _vpid="$(verifier_pid)"
    _prev_seq="$(get_field "$(latest_ev)" seq)"
    _prev_seq="${_prev_seq:-0}"
    _min_id="$(max_ev_id)"
    kill -USR1 "$_vpid" || return 1
    load_all "$REC_ABP" 298.8
    _ev="$(wait_ev_after "$_prev_seq" "" "$_min_id" 30)" || { slay -f verifier >/dev/null 2>&1 || true; return 1; }
    slay -f verifier >/dev/null 2>&1 || true
    [ "$(get_field "$_ev" state)" = "3" ] && [ "$(get_field "$_ev" reason)" = "NO_VERDICT_IN_TIME" ]
}

test_F3() {
    wait_verifier_up || return 1
    _prev_rst="$(get_field "$(ev_header)" restarts)"
    slay -f verifier >/dev/null 2>&1 || true
    _i=0
    while [ "$_i" -lt 60 ]; do
        _h="$(ev_header)"
        _up="$(get_field "$_h" up)"
        _rst="$(get_field "$_h" restarts)"
        if [ "$_up" = "1" ] && [ "${_rst:-0}" -gt "$_prev_rst" ]; then
            break
        fi
        sleep 0.2
        _i=$((_i + 1))
    done
    wait_verifier_up || return 1
    _prev_seq="$(get_field "$(latest_ev)" seq)"
    _prev_seq="${_prev_seq:-0}"
    _min_id="$(max_ev_id)"
    load_all "$REC_ABP" 298.8
    _ev="$(wait_ev_after "$_prev_seq" "" "$_min_id" 30)" || return 1
    [ "$(get_field "$_ev" state)" = "2" ] && [ "$(get_field "$_ev" reason)" = "ASY_BEATS" ]
}

test_F4() {
    wait_verifier_up || return 1
    slmctl -n /dev/slm_secondlook "stop bedsim-ppg" >/dev/null 2>&1 || return 1
    sleep 0.6
    _prev_seq="$(get_field "$(latest_ev)" seq)"
    _prev_seq="${_prev_seq:-0}"
    _min_id="$(max_ev_id)"
    on -T inject_t "$SLINJECT" abp load "$REC_PPG" 298.8 >/dev/null
    on -T inject_t "$SLINJECT" ecg load "$REC_PPG" 298.8 >/dev/null
    _ev="$(wait_ev_after "$_prev_seq" "" "$_min_id" 30)" || { slmctl -n /dev/slm_secondlook "start bedsim-ppg" >/dev/null 2>&1 || true; return 1; }
    slmctl -n /dev/slm_secondlook "start bedsim-ppg" >/dev/null 2>&1 || true
    waitfor /dev/sl/bed4/ppg 10 >/dev/null 2>&1 || true
    [ "$(get_field "$_ev" state)" = "3" ] && [ "$(get_field "$_ev" reason)" = "NO_EVIDENCE" ]
}

test_F5() {
    wait_verifier_up || return 1
    _prev_seq="$(get_field "$(latest_ev)" seq)"
    _prev_seq="${_prev_seq:-0}"
    _min_id="$(max_ev_id)"
    load_all "$REC_TRUE" 298.8
    _ev="$(wait_ev_after "$_prev_seq" "" "$_min_id" 30)" || return 1
    [ "$(get_field "$_ev" state)" = "3" ] || return 1
    _before_h="$(ev_header)"
    _out="$(on -T wardview_t "$SLFORGE" 2>&1)"
    _rc=$?
    _after_h="$(ev_header)"
    [ "$_rc" -eq 0 ] && echo "$_out" | grep -q "REFUSED" && [ "$_before_h" = "$_after_h" ]
}

test_F6() {
    wait_verifier_up || return 1
    _vpid="$(verifier_pid)"
    _prev_late="$(get_field "$(ev_header)" late)"
    _prev_seq="$(get_field "$(latest_ev)" seq)"
    _prev_seq="${_prev_seq:-0}"
    _min_id="$(max_ev_id)"
    kill -USR2 "$_vpid" || return 1
    load_all "$REC_ABP" 298.8
    _ev="$(wait_ev_after "$_prev_seq" "" "$_min_id" 30)" || return 1
    sleep 0.5
    _new_late="$(get_field "$(ev_header)" late)"
    [ "$(get_field "$_ev" state)" = "3" ] && \
    [ "$(get_field "$_ev" reason)" = "NO_VERDICT_IN_TIME" ] && \
    [ "${_new_late:-0}" -gt "$_prev_late" ]
}

test_F7() {
    wait_verifier_up || return 1
    _prev_seq="$(get_field "$(latest_ev)" seq)"
    _prev_seq="${_prev_seq:-0}"
    _min_id="$(max_ev_id)"
    load_all "$REC_ABP" 298.5
    _ev1="$(wait_ev_after "$_prev_seq" "" "$_min_id" 30)" || return 1
    [ "$(get_field "$_ev1" state)" = "2" ] || return 1
    _seq1="$(get_field "$_ev1" seq)"
    _aid="$(get_field "$_ev1" id)"
    on -T inject_t "$SLINJECT" ecg lead-off 15 >/dev/null
    on -T inject_t "$SLINJECT" ppg flatline 15 >/dev/null
    on -T inject_t "$SLINJECT" abp flatline 15 >/dev/null
    _ev2="$(wait_ev_after "$_seq1" "$_aid" 0 70)" || return 1
    [ "$(get_field "$_ev2" id)" = "$_aid" ] && [ "$(get_field "$_ev2" state)" = "3" ]
}

test_F8() {
    wait_verifier_up || return 1
    _prev_late="$(get_field "$(ev_header)" late)"
    _prev_seq="$(get_field "$(latest_ev)" seq)"
    _prev_seq="${_prev_seq:-0}"
    _min_id="$(max_ev_id)"
    on -p 30f /proc/boot/ksh -c 'while true; do :; done' >/dev/null 2>&1 &
    _hog=$!
    load_all "$REC_ABP" 298.8
    _ev="$(wait_ev_after "$_prev_seq" "" "$_min_id" 30)"
    _ok=$?
    kill -9 "$_hog" >/dev/null 2>&1 || true
    wait "$_hog" 2>/dev/null || true
    [ "$_ok" -eq 0 ] || return 1
    _new_late="$(get_field "$(ev_header)" late)"
    [ "$(get_field "$_ev" state)" = "2" ] && [ "${_new_late:-0}" -eq "$_prev_late" ]
}

TOTAL_PASS=0
TOTAL_RUN=0

for tid in F1 F2 F3 F4 F5 F6 F7 F8; do
    p=0
    i=1
    while [ "$i" -le "$ITERS" ]; do
        if "test_${tid}"; then
            p=$((p + 1))
            echo "$tid [$i/$ITERS]: PASS"
        else
            echo "$tid [$i/$ITERS]: FAIL"
        fi
        i=$((i + 1))
    done
    echo "SUMMARY $tid: $p of $ITERS passed"
    TOTAL_PASS=$((TOTAL_PASS + p))
    TOTAL_RUN=$((TOTAL_RUN + ITERS))
done

echo "OVERALL: $TOTAL_PASS of $TOTAL_RUN passed"
[ "$TOTAL_PASS" -eq "$TOTAL_RUN" ]
