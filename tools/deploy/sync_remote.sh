#!/bin/bash
# 把本地仓库（git 跟踪的文件）整包同步到远程，并在远端报告状态。
# 用法：bash tools/deploy/sync_remote.sh [--dry]
# 规范：每次调试完跑一次；只同步 tracked 文件，不动远端 .git / config / log。
set -euo pipefail

REMOTE="${REMOTE:-fs@192.168.1.5}"
RROOT="${RROOT:-D:/project/maaproject}"
LOCAL_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
TARBALL="${TMPDIR:-/tmp}/maa_sync.tgz"
DRY=0
[ "${1:-}" = "--dry" ] && DRY=1

cd "$LOCAL_ROOT" || exit 9
HEAD=$(git rev-parse HEAD)
echo "本地 HEAD: $(git log -1 --format='%h %s')"

OLD=$(ssh -o BatchMode=yes "$REMOTE" \
  "powershell -NoProfile -Command \"if (Test-Path '$RROOT/.sync_head') { (Get-Content '$RROOT/.sync_head' -Raw).Trim() } else { 'NONE' }\"" 2>/dev/null \
  | tr -d '\0\r' | grep -Ev 'WARNING|post-quantum|upgraded' | tail -1)
echo "远端上次: ${OLD:0:12}"

if [ "$MODE" = "--full" ] || [ "$OLD" = "NONE" ] || ! git cat-file -e "$OLD" 2>/dev/null; then
  echo "→ 全量"
  git ls-files -z | tar --null -T - -czf "$TARBALL"
else
  { git diff --name-only "$OLD"..HEAD 2>/dev/null; git status --porcelain | awk '{print $NF}'; } \
    | sort -u | grep -E '.' > /tmp/maa_changed.txt || true
  N=$(wc -l < /tmp/maa_changed.txt)
  echo "→ 增量，变化文件 $N"
  [ "$N" = "0" ] && { echo "无变化"; exit 0; }
  head -5 /tmp/maa_changed.txt | sed 's/^/    /'
  tr '\n' '\0' < /tmp/maa_changed.txt | xargs -0 -r tar -czf "$TARBALL" -- 2>/dev/null
fi

echo "  包体积: $(ls -lh "$TARBALL" | awk '{print $5}')"
if [ "${DRY:-0}" = "1" ]; then rm -f "$TARBALL"; exit 0; fi

scp -o BatchMode=yes -q "$TARBALL" "$REMOTE:D:/project/_xfer/maa_sync.tgz" || { echo "上传失败"; exit 1; }
rm -f "$TARBALL"

cat > /tmp/maa_apply.ps1 <<PS1
Set-Location '$RROOT'
& tar -xzf D:/project/_xfer/maa_sync.tgz
Write-Output ('extract_exit=' + \$LASTEXITCODE)
Set-Content -Path '$RROOT/.sync_head' -Value '$HEAD' -NoNewline
PS1
scp -o BatchMode=yes -q /tmp/maa_apply.ps1 "$REMOTE:D:/project/_xfer/maa_apply.ps1"
ssh -o BatchMode=yes "$REMOTE" "powershell -NoProfile -ExecutionPolicy Bypass -File D:/project/_xfer/maa_apply.ps1" 2>&1 \
  | tr -d '\0' | grep -a "extract_exit" | tail -1
echo "同步完成 → $(git rev-parse --short HEAD)"
