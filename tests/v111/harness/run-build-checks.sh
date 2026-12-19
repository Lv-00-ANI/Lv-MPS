#!/usr/bin/env bash
# Build-system verification for the v1.11 skeleton and test entries.
# Invoked by 'make v111-harness' (under the build lock) or directly.
#
# Checks:
#   1. Auto-discovered V111_SRC matches every src/v111/**/*.c EXCEPT
#      src/v111/plugins/** exactly (no legacy/external CIC/plugin wrappers, no
#      silent exclusions); M1 required kplug wrapper set is present.
#   2. Fresh custom BUILD: v111-build compiles only v111 objects; v111-check
#      passes; v111 archive contains no CIC objects and no kplug wrapper
#      objects; no legacy object is compiled into the v111 library.
#   3. External CIC (read-only): v111-cic builds libcic.a with exactly the
#      CIC sources under obj/cic using C11 flags; a missing CIC_ROOT fails with
#      a CIC-001 pointer.
#   4. v111-plugins builds kplug_*.c -> kplug/*.so standalone (no NEEDED
#      liblvmps/libcic; exports lvmps_kernel_plugin_v1); examples/v111/*.c and
#      examples/v111/python/*.c -> examples/*.so (incl. c_business.so).
#   5. Sample v111 test binary links --whole-archive liblvmps_v111.a libcic.a
#      --no-whole-archive -rdynamic PY_LIB (-lpython) -ldl/-lm/-pthread, exports
#      lvmps_*/lz2_* dynamic symbols, and embeds KPLUG/M7 example macros.
#   5b. CPython (M7): py-check verifies python3-config --includes/--embed;
#      bridge_python*.c compile with PY_INC; contract_check/tests link PY_LIB;
#      a missing PY_CONFIG fails before compiling with a clear [py] error.
#   6. Legacy lib-only in the same BUILD does not contain v111 objects.
#   7. clean with a custom BUILD removes exactly that directory (sibling kept);
#      clean refuses the repository root and in-repo non-build paths.
#   8. Bare artifact/internal goals are refused (no lock bypass).
#   9. v111 test targets exist; v111 recipe lines do not use the legacy runner
#      or legacy oracle; runner self-test (protocol) passes.
# This harness does not test mechanism behavior or lock mutual exclusion
# (lock tests are in scripts/test-lock.sh / 'make lock-test').
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
cd "$ROOT" || exit 1
MAKE_BIN="${MAKE:-make}"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/lv-mps-v111-harness.XXXXXX")" || exit 1
trap 'rm -rf -- "$TMP"' EXIT
fail=0
pass_count=0
PY_CONFIG_BIN="${PY_CONFIG:-python3-config}"
py_inc_first="$("$PY_CONFIG_BIN" --includes 2>/dev/null | awk '{print $1}')"

pass() { echo "[harness] PASS: $*"; pass_count=$((pass_count + 1)); }
note_fail() { echo "[harness] FAIL: $*" >&2; fail=1; }

# 1) auto-discovered source list ----------------------------------------------
listed="$($MAKE_BIN -s --no-print-directory LV_MPS_INTERNAL=1 _print-v111-src 2>/dev/null | sed '/^$/d' | LC_ALL=C sort)"
ondisk="$(find src/v111 -type f -name '*.c' ! -path 'src/v111/plugins/*' | LC_ALL=C sort)"
if [ -z "$listed" ]; then
    note_fail "V111_SRC is empty"
elif [ "$listed" != "$ondisk" ]; then
    note_fail "V111_SRC discovery does not match src/v111/**/*.c excluding plugins/**"
    echo "--- listed ---" >&2; printf '%s\n' "$listed" >&2
    echo "--- on disk ---" >&2; printf '%s\n' "$ondisk" >&2
elif printf '%s\n' "$listed" | grep -qv '^src/v111/'; then
    note_fail "V111_SRC contains a non-v111 path"
elif printf '%s\n' "$listed" | grep -q '^src/v111/plugins/'; then
    note_fail "V111_SRC contains src/v111/plugins/** wrapper source(s)"
else
    pass "V111_SRC auto-discovery matches src/v111/**/*.c excluding plugins/** ($(printf '%s\n' "$listed" | wc -l | tr -d ' ') files)"
fi
expected_objs="$(printf '%s\n' "$listed" | sed 's|.*/||; s|\.c$|\.o|' | LC_ALL=C sort)"

# 1c) kplug wrapper sources (excluded from V111_SRC; built as .so) ------------
plugin_src="$(find src/v111/plugins/initial -maxdepth 1 -type f -name 'kplug_*.c' 2>/dev/null | LC_ALL=C sort)"
plugin_names="$(printf '%s\n' "$plugin_src" | sed 's|.*/kplug_||; s|\.c$||' | LC_ALL=C sort)"
required_kplug="base_checkers base_types constraint decider_cic kernel_auth meta_loader type_system"
missing_kplug="$(comm -23 <(printf '%s\n' $required_kplug | LC_ALL=C sort) <(printf '%s\n' "$plugin_names") 2>/dev/null | tr '\n' ' ')"
if [ -z "$plugin_src" ]; then
    note_fail "no src/v111/plugins/initial/kplug_*.c found (M1 requires 7 initial wrappers)"
elif [ -n "$missing_kplug" ]; then
    note_fail "M1 kplug set incomplete: missing[$missing_kplug]; present=$(printf '%s\n' "$plugin_names" | tr '\n' ' ')"
else
    pass "M1 kplug wrapper set complete (7): $(printf '%s\n' "$plugin_names" | tr '\n' ' ')"
fi

# 1b) external CIC source list (read-only; must not overlap src/v111) ---------
cic_listed="$($MAKE_BIN -s --no-print-directory LV_MPS_INTERNAL=1 _print-cic-src 2>/dev/null | sed '/^$/d' | LC_ALL=C sort)"
cic_expected="$(printf '%s\n' "$cic_listed" | sed 's|.*/||; s|\.c$|\.o|' | LC_ALL=C sort)"
if [ -z "$cic_listed" ]; then
    note_fail "CIC source list is empty (external CIC missing? see CIC-001)"
elif printf '%s\n' "$cic_listed" | grep -q '^src/v111/'; then
    note_fail "CIC source list contains src/v111 paths (must be external CIC only)"
else
    pass "CIC source list discovered ($(printf '%s\n' "$cic_listed" | wc -l | tr -d ' ') external files, no src/v111)"
fi

# 2) fresh custom BUILD: v111-only build -------------------------------------
B1="$TMP/build1"
if ! "$MAKE_BIN" LV_MPS_INTERNAL=0 BUILD="$B1" v111-build >"$TMP/v111-build.log" 2>&1; then
    note_fail "make BUILD=$B1 v111-build failed"
    cat "$TMP/v111-build.log" >&2
else
    pass "v111-build succeeds in a fresh custom BUILD"
fi

# 2b) CPython (M7): config, bridge compile, missing-config fail-closed -------
if [ -z "$py_inc_first" ]; then
    note_fail "python3-config --includes is empty (CPython dev files missing?)"
else
    pass "python3-config --includes resolves ($py_inc_first)"
fi
if bash scripts/py-check.sh "$PY_CONFIG_BIN" >"$TMP/py-check.log" 2>&1; then
    pass "scripts/py-check.sh validates CPython includes + --embed --ldflags (Python.h/structmember.h compile)"
else
    note_fail "scripts/py-check.sh failed"
    cat "$TMP/py-check.log" >&2
fi
bridge_compile_bad=""
if [ ! -f "$TMP/v111-build.log" ] || ! grep -q 'src/v111/kernel/bridge/bridge_python.c' "$TMP/v111-build.log"; then
    bridge_compile_bad="$bridge_compile_bad no-bridge-compile"
fi
if [ -n "$py_inc_first" ] && ! grep -q -- "$py_inc_first" "$TMP/v111-build.log"; then
    bridge_compile_bad="$bridge_compile_bad missing-pyinc"
fi
for bsrc in src/v111/kernel/bridge/bridge_python.c src/v111/kernel/bridge/bridge_python_plugin.c src/v111/kernel/bridge/bridge_python_roles.c; do
    if ! grep -q "$bsrc" "$TMP/v111-build.log"; then bridge_compile_bad="$bridge_compile_bad not-built:$(basename "$bsrc")"; fi
done
if [ -z "$bridge_compile_bad" ]; then
    pass "v111-build compiles bridge_python*.c with PY_INC ($py_inc_first)"
else
    note_fail "v111-build bridge/PY_INC check failed:$bridge_compile_bad"
    cat "$TMP/v111-build.log" >&2
fi
if "$MAKE_BIN" LV_MPS_INTERNAL=0 PY_CONFIG="$TMP/no-such-python-config" BUILD="$TMP/missing-py" v111-build >"$TMP/py-missing.log" 2>&1; then
    note_fail "v111-build succeeded with a missing PY_CONFIG"
elif grep -q '\[py\] ERROR' "$TMP/py-missing.log" && grep -q 'PY_CONFIG' "$TMP/py-missing.log" \
        && grep -q 'python3-config\|CPython' "$TMP/py-missing.log" && [ ! -e "$TMP/missing-py/v111/liblvmps_v111.a" ]; then
    pass "missing Python config fails clearly before compile ([py] ERROR + PY_CONFIG; no v111 archive)"
else
    note_fail "missing Python config error is not clear (needs [py] ERROR + PY_CONFIG + no archive)"
    cat "$TMP/py-missing.log" >&2
fi

if [ -f "$B1/v111/liblvmps_v111.a" ]; then
    actual_objs="$(ar t "$B1/v111/liblvmps_v111.a" | LC_ALL=C sort)"
    if [ "$actual_objs" = "$expected_objs" ]; then
        pass "v111 archive contains exactly the discovered source objects"
    else
        note_fail "v111 archive object list differs from V111_SRC"
        echo "--- archive ---" >&2; printf '%s\n' "$actual_objs" >&2
        echo "--- expected ---" >&2; printf '%s\n' "$expected_objs" >&2
    fi
    cic_in_v111="$(comm -12 <(printf '%s\n' "$actual_objs") <(printf '%s\n' "$cic_expected") 2>/dev/null || true)"
    if [ -z "$cic_in_v111" ]; then
        pass "v111 archive contains no external CIC objects"
    else
        note_fail "v111 archive contains CIC object(s): $cic_in_v111"
    fi
    kplug_objs="$(printf '%s\n' "$plugin_names" | sed 's|^|kplug_|; s|$|.o|' | LC_ALL=C sort)"
    kplug_in_v111="$(comm -12 <(printf '%s\n' "$actual_objs") <(printf '%s\n' "$kplug_objs") 2>/dev/null || true)"
    if [ -z "$kplug_in_v111" ]; then
        pass "v111 archive contains no kplug wrapper objects (plugins/** excluded)"
    else
        note_fail "v111 archive contains kplug wrapper object(s): $kplug_in_v111"
    fi
    stray="$(find "$B1" -type f -name '*.o' ! -path "$B1/v111/obj/*" | LC_ALL=C sort)"
    if [ -z "$stray" ]; then
        pass "v111-build compiled no legacy objects"
    else
        note_fail "v111-build produced objects outside $B1/v111/obj"
        printf '%s\n' "$stray" >&2
    fi
else
    note_fail "v111 library missing at $B1/v111/liblvmps_v111.a"
fi

# 3) external CIC build (read-only) -------------------------------------------
# Run CIC build BEFORE v111-check: test binaries/contract_check depend on
# libcic.a, so a later v111-cic would find CIC objects already built and its
# log would contain no compile lines for the C11 flag check.
if ! "$MAKE_BIN" LV_MPS_INTERNAL=0 BUILD="$B1" v111-cic >"$TMP/cic-build.log" 2>&1; then
    note_fail "make BUILD=$B1 v111-cic failed"
    cat "$TMP/cic-build.log" >&2
else
    if [ ! -f "$B1/v111/libcic.a" ]; then
        note_fail "libcic.a missing at $B1/v111/libcic.a"
    else
        cic_objs="$(ar t "$B1/v111/libcic.a" | LC_ALL=C sort)"
        cic_objs_on_disk="$(find "$B1/v111/obj/cic" -maxdepth 1 -type f -name '*.o' 2>/dev/null | wc -l | tr -d ' ')"
        cic_src_count="$(printf '%s\n' "$cic_listed" | wc -l | tr -d ' ')"
        if [ "$cic_objs" = "$cic_expected" ] && [ "$cic_objs_on_disk" = "$cic_src_count" ]; then
            pass "v111-cic builds libcic.a with exactly the external CIC objects under obj/cic ($cic_src_count)"
        else
            note_fail "libcic.a object list or obj/cic contents differ from CIC sources"
            echo "--- archive ---" >&2; printf '%s\n' "$cic_objs" >&2
            echo "--- expected ---" >&2; printf '%s\n' "$cic_expected" >&2
            echo "--- obj/cic count ---" >&2; echo "$cic_objs_on_disk vs $cic_src_count" >&2
        fi
        cic_c11="$(grep -c -- '-std=c11' "$TMP/cic-build.log" || true)"
        cic_c17="$(grep -c -- '-std=c17' "$TMP/cic-build.log" || true)"
        cic_v111="$(grep -c 'src/v111/' "$TMP/cic-build.log" || true)"
        if [ "$cic_c11" -ge 1 ] && [ "$cic_c17" -eq 0 ] && [ "$cic_v111" -eq 0 ]; then
            pass "CIC compiled with C11 flags only (no C17, no src/v111 compile)"
        else
            note_fail "CIC compile flags wrong (std=c11 lines=$cic_c11 std=c17 lines=$cic_c17 src/v111 lines=$cic_v111)"
            cat "$TMP/cic-build.log" >&2
        fi
    fi
fi

if "$MAKE_BIN" LV_MPS_INTERNAL=0 CIC_ROOT="$TMP/no-such-cic" BUILD="$TMP/missing-cic" v111-cic >"$TMP/cic-missing.log" 2>&1; then
    note_fail "v111-cic succeeded with a missing CIC_ROOT"
elif grep -q 'CIC-001' "$TMP/cic-missing.log" && grep -q 'CIC_ROOT' "$TMP/cic-missing.log" \
        && grep -q 'no-such-cic' "$TMP/cic-missing.log" && [ ! -e "$TMP/missing-cic/v111/libcic.a" ]; then
    pass "missing external CIC fails clearly with CIC-001 pointer (no libcic.a created)"
else
    note_fail "missing external CIC error is not clear (needs CIC-001 + CIC_ROOT + no archive)"
    cat "$TMP/cic-missing.log" >&2
fi

# 3b) initial kplug wrappers + example user plugins (standalone .so) ---------
if [ -n "$plugin_src" ]; then
    if ! "$MAKE_BIN" LV_MPS_INTERNAL=0 BUILD="$B1" v111-plugins >"$TMP/kplug-build.log" 2>&1; then
        note_fail "make BUILD=$B1 v111-plugins failed"
        cat "$TMP/kplug-build.log" >&2
    else
        kplug_expected_count="$(printf '%s\n' "$plugin_src" | wc -l | tr -d ' ')"
        kplug_built_count="$(find "$B1/v111/kplug" -maxdepth 1 -type f -name 'kplug_*.so' 2>/dev/null | wc -l | tr -d ' ')"
        kplug_bad=""
        while IFS= read -r p; do
            [ -n "$p" ] || continue
            name="$(basename "$p" .c)"
            so="$B1/v111/kplug/$name.so"
            if [ ! -f "$so" ]; then kplug_bad="$kplug_bad missing:$name.so"; continue; fi
            readelf -h "$so" 2>/dev/null >"$TMP/elfh.txt" || true
            if ! grep -q 'Type:.*DYN' "$TMP/elfh.txt"; then kplug_bad="$kplug_bad not-elf-obj:$name.so"; fi
            readelf -d "$so" 2>/dev/null >"$TMP/elfd.txt" || true
            if grep -Eq 'NEEDED.*(liblvmps|libcic)' "$TMP/elfd.txt"; then kplug_bad="$kplug_bad hostlib:$name.so"; fi
            nm -D --defined-only "$so" 2>/dev/null >"$TMP/dynsyms.txt" || true
            if ! grep -q ' lvmps_kernel_plugin_v1$' "$TMP/dynsyms.txt"; then kplug_bad="$kplug_bad no-entry:$name.so"; fi
        done <<< "$plugin_src"
        if [ "$kplug_built_count" = "$kplug_expected_count" ] && [ -z "$kplug_bad" ]; then
            pass "v111-plugins builds $kplug_built_count kplug .so (ELF, no host-lib NEEDED, exports lvmps_kernel_plugin_v1)"
        else
            note_fail "kplug .so validation failed (built=$kplug_built_count expected=$kplug_expected_count)$kplug_bad"
            cat "$TMP/kplug-build.log" >&2
        fi
    fi
fi

example_src="$(find examples/v111 -type f -name '*.c' 2>/dev/null | LC_ALL=C sort)"
if [ -n "$example_src" ]; then
    if ! "$MAKE_BIN" LV_MPS_INTERNAL=0 BUILD="$B1" v111-examples >"$TMP/examples-build.log" 2>&1; then
        note_fail "make BUILD=$B1 v111-examples failed"
        cat "$TMP/examples-build.log" >&2
    else
        example_expected_count="$(printf '%s\n' "$example_src" | wc -l | tr -d ' ')"
        example_built_count="$(find "$B1/v111/examples" -maxdepth 1 -type f -name '*.so' 2>/dev/null | wc -l | tr -d ' ')"
        example_bad=""
        while IFS= read -r p; do
            [ -n "$p" ] || continue
            name="$(basename "$p" .c)"
            so="$B1/v111/examples/$name.so"
            if [ ! -f "$so" ]; then example_bad="$example_bad missing:$name.so"; continue; fi
            readelf -h "$so" 2>/dev/null >"$TMP/elfh.txt" || true
            if ! grep -q 'Type:.*DYN' "$TMP/elfh.txt"; then example_bad="$example_bad not-elf-obj:$name.so"; fi
            readelf -d "$so" 2>/dev/null >"$TMP/elfd.txt" || true
            if grep -Eq 'NEEDED.*(liblvmps|libcic)' "$TMP/elfd.txt"; then example_bad="$example_bad hostlib:$name.so"; fi
        done <<< "$example_src"
        if [ "$example_built_count" = "$example_expected_count" ] && [ -z "$example_bad" ]; then
            pass "v111-examples builds $example_built_count example .so (ELF, no host-lib NEEDED)"
        else
            note_fail "example .so validation failed (built=$example_built_count expected=$example_expected_count)$example_bad"
            cat "$TMP/examples-build.log" >&2
        fi
        if [ -f examples/v111/python/c_business.c ]; then
            cb_so="$B1/v111/examples/c_business.so"
            nm -D --undefined-only "$cb_so" 2>/dev/null >"$TMP/cb-undef.txt" || true
            if [ -f "$cb_so" ] && grep -q ' lvmps_bridge_value_' "$TMP/cb-undef.txt"; then
                pass "M7 c_business.so built from examples/v111/python/c_business.c; lvmps_bridge_value_* resolved from host"
            else
                note_fail "M7 c_business.so missing or does not reference host lvmps_bridge_value_*"
                cat "$TMP/examples-build.log" >&2
            fi
        fi
    fi
else
    pass "no examples/v111/*.c yet (optional; pending m1-loop; rules covered by sandbox)"
fi

# 3c) sample test binary link: whole-archive + -rdynamic + exported symbols --
first_test_src="$(find tests/v111/unit tests/v111/negative tests/v111/adversarial -maxdepth 1 -type f -name '*.c' 2>/dev/null | LC_ALL=C sort | sed -n '1p')"
if [ -n "$first_test_src" ]; then
    rel="${first_test_src#tests/v111/}"
    sample_bin="$B1/v111/tests/${rel%.c}"
    if "$MAKE_BIN" LV_MPS_INTERNAL=1 BUILD="$B1" "$sample_bin" >"$TMP/test-link.log" 2>&1; then
        link_bad=""
        for flag in --whole-archive --no-whole-archive -rdynamic -ldl -lm -pthread -lpython liblvmps_v111.a libcic.a 'LVMPS_V111_KPLUG_DIR=' 'LVMPS_M7_EXAMPLE_DIR='; do
            if ! grep -q -- "$flag" "$TMP/test-link.log"; then link_bad="$link_bad missingflag:$flag"; fi
        done
        if [ -n "$py_inc_first" ] && ! grep -q -- "$py_inc_first" "$TMP/test-link.log"; then link_bad="$link_bad missing-pyinc"; fi
        if ! grep -Eq -- '--no-whole-archive.*-lpython' "$TMP/test-link.log"; then link_bad="$link_bad python-not-after-whole-archive"; fi
        nm -D --defined-only "$sample_bin" 2>/dev/null >"$TMP/dynsyms.txt" || true
        if ! grep -q ' lvmps_' "$TMP/dynsyms.txt"; then link_bad="$link_bad no-lvmps-dynsym"; fi
        if ! grep -q ' lz2_' "$TMP/dynsyms.txt"; then link_bad="$link_bad no-lz2-dynsym"; fi
        readelf -d "$sample_bin" 2>/dev/null >"$TMP/sample-dyn.txt" || true
        if ! grep -q 'NEEDED.*libpython' "$TMP/sample-dyn.txt"; then link_bad="$link_bad no-libpython-needed"; fi
        if [ -z "$link_bad" ]; then
            pass "test binary links --whole-archive liblvmps_v111.a+libcic.a --no-whole-archive -rdynamic PY_LIB -ldl/-lm/-pthread; exports lvmps_*/lz2_*; embeds KPLUG/M7 macros; NEEDED libpython (sample: $first_test_src)"
        else
            note_fail "test link/flags/dynamic symbols wrong:$link_bad"
            cat "$TMP/test-link.log" >&2
        fi
    else
        note_fail "building sample v111 test binary failed: $sample_bin"
        cat "$TMP/test-link.log" >&2
    fi
elif grep -q '\$(CIC_LIB)' Makefile; then
    pass "no v111 test sources present; test link rule statically references \$(CIC_LIB)"
else
    note_fail "test link rule does not reference \$(CIC_LIB)"
fi

# v111-check links contract_check against v111 + CIC (CIC already built above).
if ! "$MAKE_BIN" LV_MPS_INTERNAL=0 BUILD="$B1" v111-check >"$TMP/v111-check.log" 2>&1; then
    note_fail "make BUILD=$B1 v111-check failed"
    cat "$TMP/v111-check.log" >&2
else
    pass "v111-check (contract + header self-containment) passes"
fi
if grep -q -- '--whole-archive' "$TMP/v111-check.log" && grep -q -- '-lpython' "$TMP/v111-check.log" \
        && grep -Eq -- '--no-whole-archive.*-lpython' "$TMP/v111-check.log"; then
    pass "contract_check links whole-archive v111 + PY_LIB (CPython embed) after --no-whole-archive"
else
    note_fail "contract_check link line lacks whole-archive/PY_LIB (CPython embed)"
    cat "$TMP/v111-check.log" >&2
fi

# 4) legacy lib-only does not mix v111 objects -------------------------------
# Basenames such as arena.o/boot.o/handle.o exist in both trees, so compare the
# legacy archive against the explicit LEGACY_SRC object list and require that
# the legacy compile log never compiles src/v111.
legacy_listed="$($MAKE_BIN -s --no-print-directory LV_MPS_INTERNAL=1 _print-legacy-src 2>/dev/null | sed '/^$/d' | LC_ALL=C sort)"
legacy_expected="$(printf '%s\n' "$legacy_listed" | sed 's|.*/||; s|\.c$|\.o|' | LC_ALL=C sort)"
if ! "$MAKE_BIN" LV_MPS_INTERNAL=0 BUILD="$B1" lib-only >"$TMP/legacy-build.log" 2>&1; then
    note_fail "legacy make BUILD=$B1 lib-only failed"
    cat "$TMP/legacy-build.log" >&2
else
    legacy_objs="$(ar t "$B1/liblvmps.a" 2>/dev/null | LC_ALL=C sort)"
    legacy_v111_compiles="$(grep -c 'src/v111/' "$TMP/legacy-build.log" || true)"
    if [ -z "$legacy_objs" ]; then
        note_fail "legacy library is empty or unreadable"
    elif [ "$legacy_objs" != "$legacy_expected" ]; then
        note_fail "legacy archive object list differs from LEGACY_SRC (mixing or missing objects)"
        echo "--- archive ---" >&2; printf '%s\n' "$legacy_objs" >&2
        echo "--- expected ---" >&2; printf '%s\n' "$legacy_expected" >&2
    elif [ "$legacy_v111_compiles" != "0" ]; then
        note_fail "legacy build log compiled src/v111 sources"
    else
        pass "legacy lib-only builds exactly LEGACY_SRC (no v111 compiles/objects; $(printf '%s\n' "$legacy_objs" | wc -l | tr -d ' ') objects)"
    fi
fi

# 4) custom clean semantics ---------------------------------------------------
C1="$TMP/cleanme"
S1="$TMP/keep-sibling"
mkdir -p "$C1/sub" "$S1"
: > "$C1/sub/file.o"
: > "$S1/keep.txt"
if "$MAKE_BIN" LV_MPS_INTERNAL=0 BUILD="$C1" clean >"$TMP/clean.log" 2>&1; then
    if [ ! -e "$C1" ] && [ -d "$S1" ] && [ -f "$S1/keep.txt" ]; then
        pass "custom-BUILD clean removed exactly that directory and kept siblings"
    else
        note_fail "custom-BUILD clean removed the wrong paths"
    fi
else
    note_fail "custom-BUILD clean failed"
    cat "$TMP/clean.log" >&2
fi

if bash scripts/clean-build.sh "$ROOT" >"$TMP/clean-root.log" 2>&1; then
    note_fail "clean-build.sh accepted the repository root"
elif [ -d "$ROOT/include/lvmps" ] && [ -f "$ROOT/Makefile" ]; then
    pass "clean refuses the repository root (repo intact)"
else
    note_fail "repository damaged after root-clean refusal test"
fi

if bash scripts/clean-build.sh include >"$TMP/clean-include.log" 2>&1; then
    note_fail "clean-build.sh accepted in-repo path 'include'"
elif [ -d "$ROOT/include/lvmps" ]; then
    pass "clean refuses in-repo paths outside build/ (include intact)"
else
    note_fail "include/ damaged after non-build clean refusal test"
fi

# 5) no lock bypass: bare artifact/internal goals are not reachable -----------
if "$MAKE_BIN" LV_MPS_INTERNAL=0 BUILD="$TMP/raw" "$TMP/raw/v111/liblvmps_v111.a" >"$TMP/raw.log" 2>&1; then
    note_fail "bare artifact target was accepted without a public entry (lock bypass)"
else
    pass "bare artifact target refused; artifacts are reachable only through a locked entry"
fi
if "$MAKE_BIN" LV_MPS_INTERNAL=0 _v111_lib >"$TMP/internal.log" 2>&1; then
    note_fail "bare internal goal was accepted without a public entry"
else
    pass "bare internal goal refused without a public entry"
fi

# 6) v111 test entries and runner self-test -----------------------------------
missing_targets=""
for t in v111-unit v111-negative v111-adversarial v111-test v111-plugins v111-examples; do
    if ! grep -q "^$t:" Makefile; then
        missing_targets="$missing_targets $t"
    fi
done
if [ -n "$missing_targets" ]; then
    note_fail "missing v111 test targets in Makefile:$missing_targets"
else
    pass "v111 build/test targets present (v111-unit, v111-negative, v111-adversarial, v111-test, v111-plugins, v111-examples)"
fi

ep_conf="tests/v111/independent/config/entrypoints.conf"
ep_missing=""
if [ ! -f "$ep_conf" ]; then
    note_fail "entry matrix missing: $ep_conf"
else
    for t in v111-build v111 v111-check v111-cic v111-plugins v111-examples \
             v111-harness v111-unit v111-negative v111-adversarial v111-test; do
        if ! grep -q "^$t|" "$ep_conf"; then ep_missing="$ep_missing $t"; fi
    done
    if [ -n "$ep_missing" ]; then
        note_fail "entry matrix ($ep_conf) missing public v111 entries:$ep_missing"
    else
        pass "entry matrix covers all public v111 entries (v111-build/v111/check/cic/plugins/examples/harness/unit/negative/adversarial/test)"
    fi
fi

v111_lines="$(grep -i 'v111' Makefile || true)"
bad_refs="$(printf '%s\n' "$v111_lines" | grep -E 'run-tests\.py|expected\.json|tests/negative|tests/unit|tests/adversarial' || true)"
if [ -n "$bad_refs" ]; then
    note_fail "v111 Makefile lines reference legacy runner/oracle paths"
    printf '%s\n' "$bad_refs" >&2
else
    pass "v111 Makefile lines do not reference the legacy runner/oracle"
fi

if python3 tests/v111/harness/runner-selftest.py >"$TMP/runner-selftest.log" 2>&1; then
    pass "runner self-test passes (negative exit-code/reason/side-effect/crash/timeout/empty-suite protocol)"
else
    note_fail "runner self-test failed"
    cat "$TMP/runner-selftest.log" >&2
fi

if [ "$fail" -ne 0 ]; then
    echo "[harness] FAIL: build-system harness reported failures"
    exit 1
fi
echo "[harness] PASS: $pass_count build-system checks passed"
