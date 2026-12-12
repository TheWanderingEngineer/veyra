#!/bin/sh
# macOS startup milestones (PERF-001 / PERF-002), the Mac counterpart of tests/perf/measure_startup.ps1.
# Covers: PERF-001, PERF-002 (measurement only)
#
# Launches Veyra.app with --veyra-perf-markers on a fresh profile under /tmp (--use-mock-keychain
# --veyra-test-file-keystore: nothing touches the login keychain), waits for the "PERFMARK omnibox_focusable" line in
# <profile>/veyra_debug.log, quits it (SIGTERM to the launched browser only, as a clean quit) and relaunches the same
# profile. Run 1 = first launch of a fresh profile; runs 2..N = warm relaunches (run 2 is excluded from the warm
# median, as in the Windows script). Times are ms after `open` was called (t0; includes LaunchServices, a few tens of
# ms, unlike the Windows script which starts at the OS process creation time) and, in brackets, after main_entered.
# Also prints the median of each "PERFSTEP feature <name> <ms>" line (feature start costs, app/features/feature.cc)
# over the warm runs, slowest first.
#
#   tests/perf/measure_startup_mac.sh [path/to/Veyra.app] [runs]
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-"$root/out/mac-arm64-dev/app/Release/Veyra.app"}
runs=${2:-8}
[ -x "$app/Contents/MacOS/Veyra" ] || { echo "Veyra.app not found: $app"; exit 2; }

work=$(mktemp -d /tmp/veyra-startup-XXXXXX)
profile="$work/profile"
mkdir -p "$profile"
log="$profile/veyra_debug.log"
results="$work/results.txt"
steps="$work/steps.txt"
: > "$results"; : > "$steps"
echo "Profile: $profile"

now_ms() { perl -MTime::HiRes=time -e 'printf "%.1f\n", time * 1000'; }

i=1
while [ "$i" -le "$runs" ]; do
  rm -f "$log"
  t0=$(now_ms)
  open -n "$app" --args "--veyra-user-data-dir=$profile" --use-mock-keychain --veyra-test-file-keystore \
    --veyra-perf-markers --veyra-shields-no-update --disable-backgrounding-occluded-windows
  pid=""
  n=0
  while [ $n -lt 300 ]; do
    pid=$(pgrep -f -- "MacOS/Veyra --veyra-user-data-dir=$profile" | head -1)
    [ -n "$pid" ] && break
    sleep 0.1; n=$((n + 1))
  done
  n=0
  while [ $n -lt 600 ] && ! grep -q 'PERFMARK omnibox_focusable' "$log" 2>/dev/null; do sleep 0.1; n=$((n + 1)); done
  sleep 2  # Late paint marks.
  perl -e '
    my ($t0, $run, $log) = @ARGV; my %m; my @steps;
    open(my $f, "<", $log) or die;
    while (<$f>) {
      $m{$1} = $2 if /PERFMARK (\S+) ([0-9.]+)/;
      push @steps, "$1 $2" if /PERFSTEP feature (\S+) ([0-9.]+)/;
    }
    my @names = qw(main_entered cef_initialized prefs_loaded window_shown ui_ready ui_first_paint ntp_first_paint omnibox_focusable);
    my @row = map { defined $m{$_} ? sprintf("%.0f", $m{$_} - $t0) : "-" } @names;
    my $me = $m{main_entered};
    my $rel = (defined $me && defined $m{omnibox_focusable}) ? sprintf("%.0f", $m{omnibox_focusable} - $me) : "-";
    print "$run @row $rel\n";
    open(my $s, ">>", $ARGV[3]) or die; print $s "$run $_\n" for @steps;
  ' "$t0" "$i" "$log" "$steps" >> "$results"
  tail -1 "$results" | awk '{printf "  run %s: window_shown %s ms, omnibox_focusable %s ms (%s after main_entered), ntp_first_paint %s ms\n", $1, $5, $9, $10, $8}'
  if [ -n "$pid" ]; then
    kill -TERM "$pid" 2>/dev/null
    n=0
    while kill -0 "$pid" 2>/dev/null && [ $n -lt 150 ]; do sleep 0.1; n=$((n + 1)); done
    if kill -0 "$pid" 2>/dev/null; then echo "  did not quit in 15 s; killing the launched browser"; kill -KILL "$pid"; fi
  fi
  sleep 2
  i=$((i + 1))
done

echo ""
echo "run main_entered cef_initialized prefs_loaded window_shown ui_ready ui_first_paint ntp_first_paint omnibox_focusable focus_after_main"
cat "$results"
perl -e '
  my ($results, $steps) = @ARGV;
  sub med { my @s = sort { $a <=> $b } @_; return "-" unless @s; my $n = @s; return $n % 2 ? $s[($n-1)/2] : ($s[$n/2-1] + $s[$n/2]) / 2; }
  open(my $f, "<", $results) or die; my (@first, @warm, @warm_rel, @shown);
  while (<$f>) { my @c = split; next if $c[8] eq "-"; if ($c[0] == 1) { push @first, $c[8]; } elsif ($c[0] >= 3) { push @warm, $c[8]; push @warm_rel, $c[9]; push @shown, $c[4]; } }
  printf "First launch (fresh profile): %s ms to omnibox_focusable\n", $first[0] // "-";
  if (@warm) { my @s = sort { $a <=> $b } @warm; printf "Warm relaunch (runs 3..): median %s ms, max %s ms to omnibox_focusable (median %s ms after main_entered; window_shown median %s ms)\n", med(@warm), $s[-1], med(@warm_rel), med(@shown); }
  open(my $g, "<", $steps) or die; my %st;
  while (<$g>) { my ($run, $name, $ms) = split; push @{$st{$name}}, $ms if $run >= 3; }
  my @rows = sort { med(@{$st{$b}}) <=> med(@{$st{$a}}) } keys %st; my $total = 0;
  print "Feature start (median over warm runs, ms):\n";
  for my $k (@rows) { my $m = med(@{$st{$k}}); $total += $m; printf "  %-14s %7.2f\n", $k, $m; }
  printf "  %-14s %7.2f\n", "(sum)", $total;
' "$results" "$steps"
rm -rf "$work"
exit 0
