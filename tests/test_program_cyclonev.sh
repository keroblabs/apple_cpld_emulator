#!/usr/bin/env bash
# No physical hardware or SSH needed.
set -Eeuo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export MOCK_ART="$tmp/art" MOCK_LOG="$tmp/calls" FPGA_PROGRAM_DIR="$tmp/runs"
mkdir -p "$tmp/bin" "$MOCK_ART"
export PATH="$tmp/bin:$PATH"
cat > "$tmp/bin/scp" <<'EOF'
#!/usr/bin/env bash
set -eu
src=${@: -2:1}
dst=${@: -1}
cp "$MOCK_ART/${src##*/}" "$dst"
EOF
cat > "$tmp/bin/openFPGALoader" <<'EOF'
#!/usr/bin/env bash
set -eu
echo "$*" >> "$MOCK_LOG"
case " $* " in
    *" --detect "*) printf 'index 0:\n\tidcode %s\n' "${MOCK_ID:-0x2b220dd}" ;;
    *) exit "${MOCK_FAIL:-0}" ;;
esac
EOF
chmod +x "$tmp/bin/"*
printf 'project=led_test\ndevice=5CEFA5F23I7\nboard=qmtechCycloneV_5ce523\n' > "$MOCK_ART/BUILD_SUCCESS"
printf 'mock RBF\n' > "$MOCK_ART/program.rbf"
(cd "$MOCK_ART" && sha256sum program.rbf > program.rbf.sha256)
remote=/home/test/rtl-build/src/cyclonev.ABC123/artifacts
run() { bash "$root/scripts/program-cyclonev.sh" "$@"; }
fail() { if run "$@"; then echo "Unexpected success: $*" >&2; exit 1; fi; }
run --detect
run --sram "$remote"
grep -Fq -- '-m program.rbf' "$MOCK_LOG"
fail --flash "$remote"
run --flash "$remote" --confirm-flash
grep -Fq -- '-f --verify program.rbf' "$MOCK_LOG"
export MOCK_ID=0x1234
: > "$MOCK_LOG"
fail --sram "$remote"
! grep -Fq -- '-m program.rbf' "$MOCK_LOG" || exit 1
unset MOCK_ID
export MOCK_FAIL=7
fail --sram "$remote"
unset MOCK_FAIL
printf 'corrupt\n' >> "$MOCK_ART/program.rbf"
: > "$MOCK_LOG"
fail --sram "$remote"
[[ ! -s "$MOCK_LOG" ]]
rm "$MOCK_ART/BUILD_SUCCESS"
fail --sram "$remote"
echo "Mock Tray programming tests passed"
