#!/bin/bash
# steps/gait-stats.sh: gait_stats <csv>, what a leg's samples show of how the stand-in moves, one line of key=value
# (steps/gaits.sh writes the samples). `bash tools/rig/steps/gait-stats.sh selftest` checks it.
#
# The columns: i, the mover's x y heading speed dir (0-255, 256 a turn) and graphSneak, the stand-in's x y heading,
# graphSpeed, graphDir (0-1, 1 a turn) shown letters and stride (u). Samples with a place missing are left out.
#   n, moving             samples used, and those where the mover's speed is above 10; the next six look at these only
#   mean, max             the distance between the two, u
#   dirgap, headgap       the mean gap of the directions (of a turn) and of the headings (rad), each the short way round
#   legs, side            % where the stand-in's graph has a speed and its foot swings (stride above 15 u); % where the mover went to a side
#   unseen                the moving samples in which the stand-in was out of the watcher's view (stride=unseen), left out of legs; only when there are any
#   sneakshown            % of all samples where the mover sneaks in which the stand-in shows it (s)
#   falsesneak            % of all the others in which it shows it
gait_stats() {
	awk -F, '
		function round(g, turn) { if (g < 0) g = -g; return g > turn / 2 ? turn - g : g }
		NR == 1 || $2 == "" || $8 == "" { next }
		{
			n++
			if ($7 == 1) { sn++; if ($13 ~ /s/) snshown++ } else { up++; if ($13 ~ /s/) upshown++ }
			if ($5 <= 10) next
			mv++; e = sqrt(($2-$8)^2 + ($3-$9)^2); sum += e; if (e > mx) mx = e
			d = $6 / 256; if ($12 != "" && $12 != "none") { dn++; dsum += round(d - $12, 1) }
			if ($10 != "" && $10 != "none") { hn++; hsum += round($4 - $10, 2 * atan2(0, -1)) }
			if ($11 + 0 > 0 && (NF < 14 || $14 + 0 > 15)) legs++
			if ($14 == "unseen") un++
			if ((d >= 0.125 && d <= 0.375) || (d >= 0.625 && d <= 0.875)) side++
		}
		END {
			printf "n=%d moving=%d mean=%.0f max=%.0f ", n, mv, mv ? sum / mv : -1, mx
			printf dn ? "dirgap=%.3f " : "dirgap=-1 ", dsum / (dn ? dn : 1)
			printf hn ? "headgap=%.3f " : "headgap=-1 ", hsum / (hn ? hn : 1)
			printf "legs=%.0f side=%.0f sneakshown=%.0f falsesneak=%.0f", (mv > un ? 100 * legs / (mv - un) : 0), mv ? 100 * side / mv : 0,
				sn ? 100 * snshown / sn : 0, up ? 100 * upshown / up : 0
			printf un ? " unseen=%d\n" : "\n", un
		}' "$1"
}

if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	bad=0; f=$(mktemp)
	t() {  # t <name> <want> <row>...
		local got; { echo header; printf '%s\n' "${@:3}"; } > "$f"; got=$(gait_stats "$f")
		if [ "$got" = "$2" ]; then echo "ok   $1"; else echo "FAIL $1: got [$got] want [$2]"; bad=1; fi
	}
	t "a strafe, its last sample stopped" "n=4 moving=3 mean=10 max=10 dirgap=0.167 headgap=0.000 legs=67 side=100 sneakshown=0 falsesneak=25" \
		1,0,0,0,0,0,0,0,0,0,0,0,---- 2,100,0,0,300,64,0,90,0,0,300,0.25,m--- 3,200,0,0,300,64,0,190,0,0,300,0.25,m--- 4,300,0,0,300,64,0,290,0,0,0,0.75,ms--
	t "a heading round the turn" "n=1 moving=1 mean=0 max=0 dirgap=0.000 headgap=0.083 legs=100 side=0 sneakshown=0 falsesneak=0" 1,0,0,3.1,300,0,0,0,0,-3.1,300,0,m---
	t "a direction round the turn" "n=1 moving=1 mean=0 max=0 dirgap=0.043 headgap=0.000 legs=100 side=0 sneakshown=0 falsesneak=0" 1,0,0,0,300,250,0,0,0,0,300,0.02,m---
	t "carried along with its legs still in one of two" "n=2 moving=2 mean=0 max=0 dirgap=0.000 headgap=0.000 legs=50 side=0 sneakshown=0 falsesneak=0" 1,0,0,0,300,0,0,0,0,0,300,0,m---,2 2,0,0,0,300,0,0,0,0,0,300,0,m---,80
	t "out of view in one of two: judged on the other" "n=2 moving=2 mean=0 max=0 dirgap=0.000 headgap=0.000 legs=100 side=0 sneakshown=0 falsesneak=0 unseen=1" 1,0,0,0,300,0,0,0,0,0,300,0,m---,unseen 2,0,0,0,300,0,0,0,0,0,300,0,m---,80
	t "nobody moved" "n=1 moving=0 mean=-1 max=0 dirgap=-1 headgap=-1 legs=0 side=0 sneakshown=0 falsesneak=0" 1,0,0,0,10,0,0,0,0,0,0,0,----
	t "a place missing" "n=0 moving=0 mean=-1 max=0 dirgap=-1 headgap=-1 legs=0 side=0 sneakshown=0 falsesneak=0" 1,0,0,0,300,0,0,,,0,0,0,----
	t "no direction read" "n=1 moving=1 mean=5 max=5 dirgap=-1 headgap=0.000 legs=0 side=0 sneakshown=0 falsesneak=0" 1,3,4,0,300,0,0,0,0,0,none,none,m---
	t "sneaking, shown in one of two" "n=2 moving=2 mean=0 max=0 dirgap=0.000 headgap=0.000 legs=100 side=0 sneakshown=50 falsesneak=0" 1,0,0,0,90,0,1,0,0,0,90,0,ms-- 2,0,0,0,90,0,1,0,0,0,90,0,m---
	[ $bad -eq 0 ] && echo "gait-stats.sh selftest: all ok"
	rm -f "$f"; exit $bad
fi
