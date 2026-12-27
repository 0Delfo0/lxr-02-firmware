#!/usr/bin/env bash
# Everything that has to pass before a branch is pushed, on this machine (#155).
# Nothing runs on GitHub.
#
#   tools/check.sh
#
# The checks run at the same time, each with its own log in build/check/:
#   firmware    clean build of the release preset, any warning fails it, memory table
#   host        tests/host with ASan and UBSan
#   tools       the tests of the Python tools, and docs/params.json is up to date
#   emu-gcc, emu-clang   tests/emu, where the tree has it (branch 33)
# Then cppcheck and clang-tidy, if installed, read the .c files the branch changed since
# it left main, or upstream/main if that is nearer.
# Their remarks on lines the branch changed are shown, and fail nothing; the rest is in
# build/check/analysis.log. A check whose files the tree does not have is left out.
#
# CHECK_ROOT=<dir> checks another checkout, for a branch older than this script.
#
# The compiler is the one in PATH. With ARM_TOOLCHAIN_DIR set to the bin/ directory of
# another one, that is used. Sizes from two compilers cannot be compared.
#
# SPDX-License-Identifier: GPL-3.0-only
set -uo pipefail
cd "${CHECK_ROOT:-$(dirname "$0")/..}" || exit 2
OUT=build/check
rm -rf "$OUT"
mkdir -p "$OUT"
export UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1

firmware() {
	cmake --preset release -B "$OUT/fw" && cmake --build "$OUT/fw" || return 1
	# from the log and not with -Werror, which does not see the linker's
	! grep -q 'warning:' "$OUT/firmware.log"
}
host() { make -C tests/host test; }
tools() {
	python3 tools/test_lxr_status.py && python3 tools/test_ref_card.py && python3 tools/gen_params.py --check
}
emu-gcc() { CC=gcc ./tests/emu/run.sh; }
emu-clang() { CC=clang ./tests/emu/run.sh; }

checks=(firmware)
[ -f tests/host/Makefile ] && checks+=(host)
[ -f tools/test_ref_card.py ] && checks+=(tools)
[ -x tests/emu/run.sh ] && checks+=(emu-gcc emu-clang)
pids=()
for c in "${checks[@]}"; do
	"$c" > "$OUT/$c.log" 2>&1 &
	pids+=($!)
done
failed=0
for i in "${!checks[@]}"; do
	if wait "${pids[$i]}"; then
		echo "ok    ${checks[$i]}"
	else
		echo "FAIL  ${checks[$i]}, see $OUT/${checks[$i]}.log"
		grep -E 'warning:|error:|FAIL|\*\*\*Failed|Error [0-9]' "$OUT/${checks[$i]}.log" | head -5
		failed=1
	fi
done
echo
GCC="${ARM_TOOLCHAIN_DIR:+$ARM_TOOLCHAIN_DIR/}arm-none-eabi-gcc"
"$GCC" --version | head -1
grep -A4 '^Memory region' "$OUT/firmware.log"

base=main; nearest=
for b in main upstream/main; do
	from="$(git merge-base HEAD "$b" 2> /dev/null)" || continue
	n="$(git rev-list --count "$from..HEAD")"
	if [ -z "$nearest" ] || [ "$n" -lt "$nearest" ]; then nearest=$n; base=$from; fi
done
mapfile -t changed < <(git diff --name-only --diff-filter=d "$base" -- 'Core/*.c' 'USB_DEVICE_MIDI/*.c')
if [ ${#changed[@]} -gt 0 ] && [ -f "$OUT/fw/compile_commands.json" ]; then
	LOG="$OUT/analysis.log"
	if command -v cppcheck > /dev/null; then
		# it does not know the compiler, and stops at CMSIS's #error without these
		cppcheck -q -j2 --enable=warning,portability -D__GNUC__=14 -D__ARM_ARCH_7EM__=1 -D__ARM_FP=14 \
			-D__VFP_FP__=1 --suppress='*:Drivers/*' --suppress='*:Middlewares/*' \
			--project="$OUT/fw/compile_commands.json" "${changed[@]/#/--file-filter=*}" >> "$LOG" 2>&1 &
	fi
	if command -v clang-tidy > /dev/null; then
		# one flag clang does not have, and gcc's own idea of where the C library is
		mkdir -p "$OUT/tidy"
		sed 's/ -mfp16-format=ieee//' "$OUT/fw/compile_commands.json" > "$OUT/tidy/compile_commands.json"
		args=(--extra-arg-before=--target=arm-none-eabi)
		while read -r dir; do args+=("--extra-arg=-isystem$(realpath "$dir")"); done < <(
			LC_ALL=C "$GCC" -mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard --specs=nano.specs -xc -E -v /dev/null 2>&1 |
				sed -n '/^#include </,/^End/p' | grep '^ ' | grep -v 'lib/gcc/arm-none-eabi/[0-9.]*/include')
		off='easily-swappable-parameters reserved-identifier narrowing-conversions implicit-widening-of-multiplication-result
			macro-parentheses branch-clone switch-missing-default-case assignment-in-if-condition signed-char-misuse casting-through-void'
		tidy='-*,bugprone-*,clang-analyzer-*,-clang-analyzer-security.insecureAPI*,-clang-analyzer-core.FixedAddressDereference,-clang-analyzer-deadcode.DeadStores'
		for c in $off; do tidy+=",-bugprone-$c"; done
		printf '%s\0' "${changed[@]}" | xargs -0 -P3 -n3 clang-tidy -p "$OUT/tidy" --quiet "${args[@]}" --checks="$tidy" > "$OUT/tidy/out.txt" 2> /dev/null
	fi
	wait
	cat "$OUT/tidy/out.txt" >> "$LOG" 2> /dev/null
	echo
	python3 - "$LOG" "$base" "${changed[@]}" <<-'PY'
	import os, re, subprocess, sys
	log, base, files = sys.argv[1], sys.argv[2], sys.argv[3:]
	new = set()
	for f in files:
	    for m in re.finditer(r"^@@ -\S+ \+(\d+)(?:,(\d+))? @@", subprocess.run(
	            ["git", "diff", "-U0", base, "--", f], capture_output=True, text=True, errors="replace").stdout, re.M):
	        new |= {(f, n) for n in range(int(m[1]), int(m[1]) + int(m[2] or 1))}
	seen = {}
	for line in open(log, errors="replace"):
	    m = re.match(r"(\S+?):(\d+):\d+: (error|warning|portability): (.*)", line)
	    if m:
	        seen[(os.path.relpath(m[1]), int(m[2]), m[4].strip())] = m[3]
	here = [k for k in sorted(seen) if k[:2] in new]
	broken = [k for k in seen if "file not found" in k[2] or "#error" in k[2]]
	print(f"analysis: {len(here)} remark(s) on changed lines, {len(seen)} in the {len(files)} changed file(s), {log}")
	for f, n, text in here:
	    print(f"  {f}:{n}: {text}")
	if broken:
	    print("  the analysis is INCOMPLETE:", broken[0])
	PY
fi
exit $failed
