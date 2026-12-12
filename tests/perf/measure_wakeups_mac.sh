#!/bin/sh
# macOS idle wakeups and CPU (PERF-014), the Mac counterpart of tests/perf/measure_wakeups.ps1.
# Covers: PERF-014 (measurement only)
#
# Launches Veyra.app (test build: the test-only CDP port) on a fresh profile under /tmp (--use-mock-keychain
# --veyra-test-file-keystore: nothing touches the login keychain) with veyra://settings/ open, optionally turns the
# Agent Connector on through that page ("agent" as 3rd argument; tests/perf/agent_on.mjs), lets it settle SETTLE
# seconds, then samples `top` (no sudo) for the launched browser process: idle wakeups/s (IDLEW: wakeups of an idle
# process, the energy cost PERF-014 limits) and CPU %. Repeats RUNS times; prints one line per run and the medians.
#
#   tests/perf/measure_wakeups_mac.sh [path/to/Veyra.app] [runs] [agent]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
runs=${2:-3}
mode=${3:-}
SETTLE=${SETTLE:-45}
SAMPLE=${SAMPLE:-60}
# START=ntp: open the new tab page instead of veyra://settings/ (PERF-010 memory: 1 window + NTP; no connector).
START=${START:-settings}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }
node=$(command -v node || echo /opt/homebrew/bin/node)
results=$(mktemp /tmp/veyra-wakeups-XXXXXX)

i=1
while [ "$i" -le "$runs" ]; do
  run=$(mktemp -d /tmp/veyra-wakeups-run-XXXXXX)
  profile="$run/profile"
  mkdir -p "$profile"
  cdp=$((20000 + ($$ + i * 37) % 15000))
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    --veyra-shields-no-update "--veyra-test-remote-debugging-port=$cdp" $( [ "$START" = ntp ] || echo --veyra-start-url=veyra://settings/ )
  pid=""
  n=0
  while [ $n -lt 300 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; n=$((n + 1))
  done
  if [ -n "$pid" ]; then
    if [ "$mode" = agent ]; then
      echo "  $("$node" "$here/agent_on.mjs" "$cdp" $((cdp + 7)))"
    fi
    sleep "$SETTLE"
    # top's IDLEW (idle wakeups) and CSW (context switches) are totals since the process started: read them twice,
    # SAMPLE s apart. CPU: total CPU time of every process of this instance (helpers carry the profile path).
    snap() {
      top -l 1 -pid "$pid" -stats pid,idlew,csw 2>/dev/null | awk -v p="$pid" '$1 == p { gsub(/\+/, "", $3); print $2, $3 }'
    }
    cputime() {
      ps -o time= -p "$(pgrep -d, -f -- "$profile")" 2>/dev/null |
        awk '{ n = split($1, t, ":"); s = 0; for (k = 1; k <= n; k++) s = s * 60 + t[k]; sum += s } END { printf "%.3f\n", sum }'
    }
    set -- $(snap); w0=${1:-0}; c0=${2:-0}; t0=$(cputime)
    sleep "$SAMPLE"
    set -- $(snap); w1=${1:-0}; c1=${2:-0}; t1=$(cputime)
    idlew=$(echo "scale=2; ($w1 - $w0) / $SAMPLE" | bc)
    csw=$(echo "scale=2; ($c1 - $c0) / $SAMPLE" | bc)
    cpu=$(echo "scale=3; 100 * ($t1 - $t0) / $SAMPLE" | bc)
    # Memory (PERF-010/012/013): physical footprint per process of this instance, MB.
    mem=$(for p in $(pgrep -f -- "$profile"); do
            footprint -p "$p" 2>/dev/null | awk -v p="$p" '/Footprint:/ { for (k = 1; k <= NF; k++) if ($k == "Footprint:") { v = $(k+1); u = $(k+2) } }
              END { if (u == "KB") v /= 1024; if (u == "GB") v *= 1024; print p, v }'
          done)
    total=$(echo "$mem" | awk '{ s += $2 } END { printf "%.1f", s }')
    browser=$(echo "$mem" | awk -v b="$pid" '$1 == b { printf "%.1f", $2 }')
    nproc=$(echo "$mem" | grep -c .)
    echo "  run $i: browser process idle wakeups ${idlew}/s, context switches ${csw}/s; all processes CPU ${cpu} % of one core; footprint ${total} MB in ${nproc} processes (browser ${browser} MB)"
    echo "$cpu $idlew $csw $total $browser" >> "$results"
    kill -TERM "$pid" 2>/dev/null
    n=0
    while kill -0 "$pid" 2>/dev/null && [ $n -lt 150 ]; do sleep 0.1; n=$((n + 1)); done
    kill -0 "$pid" 2>/dev/null && kill -KILL "$pid"
  else
    echo "  run $i: Veyra did not start"
  fi
  rm -rf "$run"
  sleep 2
  i=$((i + 1))
done
perl -e '
  my ($f, $sample) = @ARGV; open(my $h, "<", $f) or die; my (@c, @w, @k, @m, @b);
  while (<$h>) { my @x = split; push @c, $x[0]; push @w, $x[1]; push @k, $x[2]; push @m, $x[3]; push @b, $x[4]; }
  sub med { my @s = sort { $a <=> $b } @_; my $n = @s; return 0 unless $n; return $n % 2 ? $s[($n-1)/2] : ($s[$n/2-1] + $s[$n/2]) / 2; }
  printf "Median over %d runs: browser process idle wakeups %.2f/s, context switches %.2f/s; all processes CPU %.3f %% of one core; footprint %.1f MB (browser %.1f MB)\n", scalar(@c), med(@w), med(@k), med(@c), med(@m), med(@b);
' "$results"
rm -f "$results"
exit 0
