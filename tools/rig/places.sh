# places.sh: where each cell the rig and the fast lanes put a player in is, in the game's data (Skyrim.esm; a Creation's cell in Update.esm), sourced by env.sh and
# read by tools/fastlane/proof.ps1 (one row a line). `coc` answers "ran"
# whatever it is given: RiftenExterior01, which is no cell, left the player standing where they were and the step went on.
# So a coc counts only once the player is read there (is_at). A cell without a row here is refused by name: add its row.
#   <editor id> <form id> <worldspace> <grid x,y>     "- -" for an interior
PLACES='
Riverwood 00009732 0000003C 4,-12
RiverwoodBridge 000096F3 0000003C 5,-10
RiverwoodSleepingGiantInn 000133C6 - -
WinterholdCollegeHallofTheElements 0001380E - -
Whiterun 00009655 0000003C 8,-5
WhiterunOrigin 0001A27F 0001A26F 4,-2
WhiterunSkyforge 0001A272 0001A26F 7,-1
WhiterunDragonsreach 000165A3 - -
WhiterunBreezehome 000165A8 - -
WindhelmHjerim 00016778 - -
WhiterunBanneredMare 0001605E - -
WhiterunExterior01 0000961B 0000003C 4,-3
SolitudeExterior01 0000927B 0000003C -17,25
WindhelmExterior01 0000B4BB 0000003C 32,8
MarkarthExterior01 0000717A 0000003C -42,1
MarkarthOrigin 00020EE7 00016D71 -43,1
RiftenCityNorthGateExterior 0000BCAF 0000003C 42,-23
LoreiusFarmExterior 00009102 0000003C 7,6
MixwaterMillExterior 000095E6 0000003C 26,-2
SnowShodFarmExterior01 0000BD35 0000003C 40,-27
QASmoke 00032AE7 - -
WarehouseBookshelves 000A0359 - -
WarehouseCrafting 00104871 - -
WarehousePrefabs 0009174E - -
WarehouseTraps 000243DF - -
DLC1VampireCastleBossRoom 02019DFE - -
SolitudeCastleDour 000213A0 - -
RiftenEsbernsVault 0003B696 - -
DarkBrotherhoodSanctuary 000AD5A1 - -
BleakFallsBarrow01 000371DE - -
Volunruud01 000151FB - -
LabyrinthianPriestSanctuary 00081D5B - -
HighHrothgar 00087764 - -
NightcallerTemple01 0009AA4A - -
BleakFallsBarrow02 000371DD - -
EmbershardMine01 000B6BE6 - -
HonningbrewMeadery02 0003D35A - -
Irkngthand02 0007614C - -
Irkngthand04 000466CB - -
SnowVeilSanctum02 00025E24 - -
ThalmorEmbassy01 0007C98B - -
Sovngarde01 00095C44 - -
MarkarthAbandonedHouse 00018BE9 - -
SolitudeCastleDourEmperorsTower 00019454 - -
NightingaleHall01 00039850 - -
Avanchnzel03 0004C6DD - -
HighGateRuins03 0002F83D - -
Folgunthur01 00015280 - -
HobsFallCave01 0001525F - -
Valthume02 000336FB - -
ccKRTSSE001QPInterior01 01002FD6 - -
ccKRTSSE001QPInterior03 01002FD4 - -
SolitudeBluePalace 00016A04 - -
FalkreathWatchtowerExterior 00009BFD 0000003C -9,-18
ReachwaterRock01 00015226 - -
DLC2GyldenhulBarrow01 040142F6 - -
HelgenKeep01 0005DE24 - -
NilheimExterior02 00009779 0000003C 26,-15
DLC1VampireCastleDungeon02 0200285A - -
KilkreathRuins03 00027D1C - -
'
place_row() { awk -v n="$1" 'NF == 4 && tolower($1) == tolower(n) { print $2, $3, $4; exit }' <<<"$PLACES"; }
# is_at <cell> <where reply>: 0 when that player is there: in that interior, or outside in its worldspace on the cell or one next
# to it (a cell's marker can stand at its edge); 1 when not; 2 when the cell has no row
is_at() {
	local form world grid row; row=$(place_row "$1"); [ -n "$row" ] || return 2
	read -r form world grid <<<"$row"
	[[ $2 == cell=* ]] || return 1
	if [ "$world" = - ]; then [ "$(field cell "$2")" = "$form" ]; return; fi
	[ "$(field world "$2")" = "$world" ] && [[ $2 =~ pos=\((-?[0-9.]+),(-?[0-9.]+), ]] || return 1
	awk -v x="${BASH_REMATCH[1]}" -v y="${BASH_REMATCH[2]}" -v g="$grid" 'function fl(v) { return v < int(v) ? int(v) - 1 : int(v) }
		BEGIN { split(g, c, ","); dx = fl(x / 4096) - c[1]; dy = fl(y / 4096) - c[2]; exit !(dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1) }'
}
# coc_may_run <the reply to a coc>: 0 for ran, and for no answer in the channel's 10 s: a coc that itself holds the game's main
# thread that long still ends in the cell, one that was still waiting then is dropped by the plugin (src/DevChannel.cpp). Only
# where the player is (is_at) tells which, so the caller waits for that; any other reply is a refusal.
coc_may_run() { [ "$1" = ran ] || [[ $1 == "error: timed out waiting for the game's main thread"* ]]; }
# place_where <cell>: what `where` says of a player in the middle of it, for the self-tests' fake games
place_where() {
	local form world grid; read -r form world grid <<<"$(place_row "$1")"
	if [ "$world" = - ]; then echo "cell=$form world=00000000 pos=(1,2,3) menus=HUD_Menu modal=0"
	else echo "cell=$form world=$world pos=($((${grid%,*} * 4096 + 2048)),$((${grid#*,} * 4096 + 2048)),0) menus=HUD_Menu modal=0"; fi
}
