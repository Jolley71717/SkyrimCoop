#!/bin/bash
# steps/menu-read.sh: reading the `menu` reply (src/game/Menu.cpp, Describe), for steps/menu.sh. After " rows=" come the
# rows to the end of the line, divided by commas: an id, "(off)" when it can't be chosen, ":" and its value when it has one.
# The ids set:<key>, option:<value>, friend:<n> and member:<n> (the waiting room's) hold a colon of their own. `... menu-read.sh selftest` checks it.

# _menu_rows <reply>: "id<tab>1 or 0 (on)<tab>value", a row a line
_menu_rows() {
	[[ $1 == *" rows="* ]] || return 0
	tr ',' '\n' <<<"${1#* rows=}" | awk '{
		p = match($0, /^(set|option|friend|member):/) ? RLENGTH : 0
		rest = substr($0, p + 1); c = index(rest, ":")
		id = c ? substr(rest, 1, c - 1) : rest; v = c ? substr(rest, c + 1) : ""; on = 1
		if (id ~ /\(off\)$/) { on = 0; sub(/\(off\)$/, "", id) }
		print substr($0, 1, p) id "\t" on "\t" v }'
}
menu_ids() { _menu_rows "$1" | cut -f1; }                                                             # the ids in order
menu_has() { menu_ids "$2" | grep -qxF -- "$1"; }                                                      # menu_has <id> <reply>
menu_value() { _menu_rows "$2" | awk -F'\t' -v id="$1" '$1 == id { print $3; f = 1; exit } END { if (!f) print "" }'; }
menu_on() { [ "$(_menu_rows "$2" | awk -F'\t' -v id="$1" '$1 == id { print $2; exit }')" = 1 ]; }
# menu_down <id> <reply>: how many times Down from the focus to that row (negative: Up); 1 when either is not there
menu_down() {
	local focus; focus=$(sed -n 's/.* focus=\([^ ]*\).*/\1/p' <<<"$2")
	menu_ids "$2" | awk -v id="$1" -v at="$focus" '$0 == id { a = NR } $0 == at { b = NR } END { if (!a || !b) exit 1; print a - b }'
}

if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	bad=0; t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	R="open=1 page=settings focus=set:iMaxPlayers top=0 typing=0 rows=set:sPlayerName,set:iMaxPlayers:4,set:sLanguage:The game's language,invite(off),set:bHost:Off,back"
	t "ids" "$(menu_ids "$R" | tr '\n' ' ')" "set:sPlayerName set:iMaxPlayers set:sLanguage invite set:bHost back "
	t "has" "$(menu_has set:bHost "$R" && echo yes)" yes
	t "has: part of an id is not it" "$(menu_has set:i "$R" || echo no)" no
	t "value" "$(menu_value set:iMaxPlayers "$R")" 4
	t "value: with spaces" "$(menu_value set:sLanguage "$R")" "The game's language"
	t "value: none" "$(menu_value set:sPlayerName "$R")" ""
	t "on" "$(menu_on back "$R" && echo yes)" yes
	t "on: off" "$(menu_on invite "$R" || echo no)" no
	t "on: not there" "$(menu_on leave "$R" || echo no)" no
	t "down" "$(menu_down back "$R")" 4
	t "down: above" "$(menu_down set:sPlayerName "$R")" -1
	t "down: not there" "$(menu_down leave "$R" || echo no)" no
	O='page=options focus=back rows=option::Chosen,option:en,friend:0,back'
	t "ids: an option of no value, a friend" "$(menu_ids "$O" | tr '\n' ' ')" "option: option:en friend:0 back "
	t "value: an option of no value" "$(menu_value option: "$O")" Chosen
	M='page=room focus=member:1 rows=member:0,member:1,start(off),back'
	t "ids: the waiting room's members" "$(menu_ids "$M" | tr '\n' ' ')" "member:0 member:1 start back "
	t "down: from a member" "$(menu_down back "$M")" 2
	[ $bad -eq 0 ] && echo "menu-read.sh selftest: all ok"
	exit $bad
fi
