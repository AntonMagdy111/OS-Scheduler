#!/bin/bash
# Regression tests: runs test cases in tests/<case>/ and compares the output
# with expected.log / expected.perf, and (Phase 2, RR) expected.memory.log.
# params: <algorithm> <quantum> <context_switch> [memory_policy] [bonus 0|1|2]
#   bash tests/run_tests.sh                    -> fast, all cases via sim.out
#   bash tests/run_tests.sh --ipc              -> full Linux IPC on all cases
#   bash tests/run_tests.sh --ipc --quick      -> full Linux IPC on 6 core cases
#   bash tests/run_tests.sh --ipc <case1> ...  -> full Linux IPC on named cases
cd "$(dirname "$0")/.." || exit 1

mode="sim"
if [ "$1" == "--ipc" ]; then
    mode="ipc"
    shift
fi

cases=()
if [ "$1" == "--quick" ]; then
    cases=(single_process_a3 sjf_example rr_example hpf_output_example hpf_inheritance_example p2_doc_example_buddy p2_wait_queue_order p2_sjf_ignores_memory bonus_compact_slide bonus_swap_basic)
elif [ "$#" -gt 0 ]; then
    cases=("$@")
else
    for dir in tests/*/; do
        [ -d "$dir" ] && cases+=("$(basename "$dir")")
    done
fi

EXPECTED_HEADER="#At time x process y state arr w total z remain y wait k"

passed=0
failed=0
for name in "${cases[@]}"; do
    dir="tests/$name"
    if [ ! -d "$dir" ]; then
        echo "FAIL  $name (directory not found)"
        failed=$((failed + 1))
        continue
    fi
    if [ -f "$dir/params" ]; then
        read -r algorithm quantum switch policy bonus < "$dir/params"
    elif [ -f "$dir/args" ]; then
        read -r algorithm quantum switch policy bonus < "$dir/args"
    else
        continue
    fi
    [ -z "$quantum" ] && quantum=1
    [ -z "$switch" ] && switch=1
    [ -z "$policy" ] && policy=1
    [ -z "$bonus" ] && bonus=0

    # Remove stale outputs before running so a failed run can never match old files.
    rm -f /tmp/scheduler_test.log /tmp/scheduler_test.perf /tmp/scheduler_test.memory.log
    if [ "$mode" == "ipc" ]; then
        rm -f scheduler.log scheduler.perf memory.log
    fi

    if [ "$mode" == "sim" ]; then
        timeout 60 ./sim.out --bonus "$bonus" "$dir/processes.txt" "$dir/resources.txt" "$algorithm" "$quantum" "$switch" "$policy" \
            /tmp/scheduler_test.log /tmp/scheduler_test.perf /tmp/scheduler_test.memory.log
        rc=$?
    else
        ./process_generator.out "$dir/processes.txt" "$dir/resources.txt" \
            "$algorithm" "$quantum" "$switch" "$policy" "$bonus" > /dev/null
        rc=$?
        if [ -f scheduler.log ]; then cp scheduler.log /tmp/scheduler_test.log; fi
        if [ -f scheduler.perf ]; then cp scheduler.perf /tmp/scheduler_test.perf; fi
        if [ -f memory.log ]; then cp memory.log /tmp/scheduler_test.memory.log; fi
    fi

    if [ "$rc" -ne 0 ]; then
        echo "FAIL  $name (exit code $rc)"
        failed=$((failed + 1))
        continue
    fi

    if [ ! -f /tmp/scheduler_test.log ] || [ ! -f /tmp/scheduler_test.perf ]; then
        echo "FAIL  $name (missing output files)"
        failed=$((failed + 1))
        continue
    fi

    # Phase 2: memory.log exists for RR only, and must match when expected.
    if [ "$algorithm" != "2" ] && [ -f /tmp/scheduler_test.memory.log ]; then
        echo "FAIL  $name (memory.log created for a non-RR algorithm)"
        failed=$((failed + 1))
        continue
    fi
    if [ -f "$dir/expected.memory.log" ] && ! cmp -s "$dir/expected.memory.log" /tmp/scheduler_test.memory.log; then
        echo "FAIL  $name (memory.log differs)"
        diff "$dir/expected.memory.log" /tmp/scheduler_test.memory.log | head -10
        failed=$((failed + 1))
        continue
    fi

    # Explicitly check the log header line on generated scheduler.log.
    first_line=$(head -n 1 /tmp/scheduler_test.log)
    if [ "$first_line" != "$EXPECTED_HEADER" ]; then
        echo "FAIL  $name (unexpected header: $first_line)"
        failed=$((failed + 1))
        continue
    fi

    # In --ipc mode, verify no leaked IPC objects or lingering worker/clock processes.
    if [ "$mode" == "ipc" ]; then
        if command -v ipcs >/dev/null 2>&1; then
            leaked_shm=$(ipcs -m | awk 'tolower($1)=="0x0000012c" {print $1}')
            leaked_msg=$(ipcs -q | awk 'tolower($1)=="0x00000190" || tolower($1)=="0x000001f4" {print $1}')
            if [ -n "$leaked_shm" ] || [ -n "$leaked_msg" ]; then
                echo "FAIL  $name (leaked IPC objects: shm=$leaked_shm msg=$leaked_msg)"
                failed=$((failed + 1))
                continue
            fi
        fi
        if command -v pgrep >/dev/null 2>&1; then
            if pgrep -x clk.out >/dev/null 2>&1 || pgrep -x scheduler.out >/dev/null 2>&1 || pgrep -x process.out >/dev/null 2>&1; then
                echo "FAIL  $name (lingering child processes after exit)"
                failed=$((failed + 1))
                continue
            fi
        fi
    fi

    grep -v '^#' "$dir/expected.log" > /tmp/expected_nocomment.log
    grep -v '^#' /tmp/scheduler_test.log > /tmp/actual_nocomment.log

    if diff -q /tmp/expected_nocomment.log /tmp/actual_nocomment.log > /dev/null &&
       diff -q "$dir/expected.perf" /tmp/scheduler_test.perf > /dev/null; then
        echo "PASS  $name"
        passed=$((passed + 1))
    else
        echo "FAIL  $name"
        diff /tmp/expected_nocomment.log /tmp/actual_nocomment.log
        diff "$dir/expected.perf" /tmp/scheduler_test.perf
        failed=$((failed + 1))
    fi
done
echo "Passed: $passed  Failed: $failed"
[ "$failed" -eq 0 ]
