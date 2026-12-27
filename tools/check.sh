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
#   cppcheck    on the .c files that differ from main; it is shown and fails nothing
#
# The compiler is the one in PATH. With ARM_TOOLCHAIN_DIR set to the bin/ directory of
# another one, that is used. Sizes from two compilers cannot be compared.
#
# SPDX-License-Identifier: GPL-3.0-only
set -uo pipefail
cd "$(dirname "$0")/.." || exit 2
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

checks=(firmware host tools)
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
"${ARM_TOOLCHAIN_DIR:+$ARM_TOOLCHAIN_DIR/}arm-none-eabi-gcc" --version | head -1
grep -A4 '^Memory region' "$OUT/firmware.log"

if command -v cppcheck > /dev/null && [ -f "$OUT/fw/compile_commands.json" ]; then
	filters=()
	while read -r f; do [ -f "$f" ] && filters+=("--file-filter=*$f"); done \
		< <(git diff --name-only main -- 'Core/*.c' 'USB_DEVICE_MIDI/*.c')
	if [ ${#filters[@]} -gt 0 ]; then
		# it does not know the compiler, and stops at CMSIS's #error without these
		cppcheck -q -j4 --enable=warning,portability -D__GNUC__=14 -D__ARM_ARCH_7EM__=1 -D__ARM_FP=14 \
			-D__VFP_FP__=1 --suppress='*:Drivers/*' --suppress='*:Middlewares/*' \
			--project="$OUT/fw/compile_commands.json" "${filters[@]}" 2> "$OUT/cppcheck.log" > /dev/null
		echo
		echo "cppcheck: $(grep -cE ': (error|warning|portability):' "$OUT/cppcheck.log") remark(s) in ${#filters[@]} file(s), $OUT/cppcheck.log"
	fi
fi
exit $failed
