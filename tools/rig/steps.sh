#!/bin/bash
# steps.sh: the named steps of smoke.sh, each a function step_<name> that makes asserting checks (assert.sh) from what
# both games say over their developer channels and write in their plugin logs. Sourced by smoke.sh after assert.sh and
# crashlib.sh; tools/rig/README.md says how a new feature adds its step.
#
# Every step reads both games, and every step that moves something does it both ways: the VM's player while the host
# watches, then the host's while the VM watches. Movement is the game's own: the virtual pad (dev `pad`, `walkto`)
# pushes a stick or a button and the game moves the player; nothing is placed or moved by a script, except `coc` from
# the main menu to reach the scene (console placement, said in the run's log as a HEAL).
#
# The host's game never saves and never loads (it may hold the maintainer's own saves): the save steps save and load on
# the VM only, under $SAVE_NAME, and smoke.sh moves that save aside (never deletes it) when the run ends.
#
# `bash tools/rig/steps.sh selftest` checks the steps' reading of the games' replies with both games faked.
[ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ] && : "${VM_SSH:=selftest-no-vm}" && export SKYRIMCOOP_STAGE=${SKYRIMCOOP_STAGE:-$(mktemp -d)}
declare -F record >/dev/null || . "$(dirname "${BASH_SOURCE[0]}")/assert.sh"
declare -F crash_scan >/dev/null || . "$RIG/crashlib.sh"

VM_RUN=${VM_RUN:-C:/F4MP/in-vm-run.ps1}
SMOKE_CELL=${SMOKE_CELL:-Riverwood}      # where both players are put with coc when a game is at its main menu (open ground)
JOIN=${JOIN:-dev}                        # dev: steam join <id> (about 17 s); url: the VM's Steam is given steam://joinlobby (an invite's path, about 2 min; the menu group and the soak)
SAVE_NAME=${SAVE_NAME:-SkyrimCoopRig}    # the VM's test save (never the host's)
NEAR=${NEAR:-1500}                       # units: two players further apart than this are put together again with coc
# Each mover's legs, "x,y,speed[,sprint]" (pad stick 0-1). "@x,y" is a place in the world, "dx,dy" is counted from where
# the player stands. The default legs are places in Riverwood, on or close to lines a player has walked on the rig:
# north from where coc puts them, then along the road. Counted from the player, the legs met a fence or a house whenever
# the start was a little off, and a second attempt began where the first had stuck. From a place, an attempt goes back to
# the route. The host's lane is 130 u south of the VM's and it never goes north of it, so neither walks into the other's
# stand-in at rest. Runs, a sprint along the road, then two walks back; the host's last one stops short of where its first
# leg ends, so that leg is a real one when the route is walked again. Another SMOKE_CELL needs its own legs.
MOVE_LEGS_VM=${MOVE_LEGS_VM:-"@18300,-47347,1.0 @17290,-47347,1.0 @18550,-47347,1.0,sprint @17900,-47347,0.35 @17290,-47347,0.35"}
MOVE_LEGS_HOST=${MOVE_LEGS_HOST:-"@17400,-47480,1.0 @18500,-47350,1.0,sprint @17900,-47421,0.35 @17600,-47456,0.35"}   # the line from (17400,-47480) to (18500,-47350): clear of the rock near (18017,-47467) the player climbs
# The limits a stand-in is held to. A friend's state is drawn about 100 ms late (src/game/StateBuffer.h), about 40 u at a
# run; the samples of the two games are not taken at the same moment either.
LIMIT_REST=${LIMIT_REST:-60}            # u: the stand-in from its friend once both stand still
LIMIT_MEAN=${LIMIT_MEAN:-150}           # u: the mean distance while moving (a FAIL above it)
SOFT_MEAN=${SOFT_MEAN:-80}              # u: ... a WARN above it
LIMIT_MAX=${LIMIT_MAX:-400}             # u: the largest distance while moving
LIMIT_FOLLOW=${LIMIT_FOLLOW:-80}        # %: the stand-in covers at least this much of its friend's way
LIMIT_LEGS=${LIMIT_LEGS:-50}            # %: of the samples where the friend moves, the stand-in's graph has a Speed and its foot swings (stride= above 15 u) in this many
LIMIT_JOIN_MS=${LIMIT_JOIN_MS:-20000}   # ms: a join slower than this is a WARN
LIMIT_SPRINT=${LIMIT_SPRINT:-50}        # %: of the samples where the friend sprints, the stand-in shows a sprint (shown r) in this many
MIN_SPRINT_SAMPLES=${MIN_SPRINT_SAMPLES:-3}  # a sprint leg with fewer samples where the friend sprints is not judged (RIG)
LIMIT_FALSE_SPRINT=${LIMIT_FALSE_SPRINT:-10}  # %: in a leg with no sprint, the stand-in shows one in at most this many samples
LIMIT_HEADING=${LIMIT_HEADING:-0.15}    # rad: at rest, the stand-in faces within this of the way its friend faces
MIN_TICK_RATE=${MIN_TICK_RATE:-20}      # ticks/s: a game slower than this (a display asleep, a starved machine) is the rig's fault

# Each step's one line, for smoke.sh --list and the README.
declare -A STEP_INFO=(
	[preflight]="both games run the same build, 1.7.104, the Address Library, Steam, the tick; the host loaded no save"
	[world]="both players in the world with no box open, near each other (coc $SMOKE_CELL from the main menu if not); each given a face of its own for the run (faces distinct, in memory, put back at the end)"
	[join]="the host hosts, the VM joins over Steam (by lobby id; --join url: an invite's path), both say so; the join's time"
	[see]="each game has a stand-in of the other, placed, dressed and named, offering no talk and blocked from activation, where its friend stands and facing its way; no strays"
	[mirror]="first the faces (dev describe face=, a hash of the head parts, sliders, tint colours, hair colour, race, sex and weight, read from the loaded actor): the two rig characters must not share a face (a FAIL: give them different faces), no stand-in may show its preset's face or the face of its own game's player (swapped or default), and each player's face is its stand-in's in the other game, both ways (again at every later mirror point, where a player's own face changed since is a regression); then each person read in both games as the game has it loaded (dev describe: the engine's state, not the mod's books) and compared field by field, both ways: each player against its stand-in in the other game, and NPCs each game runs against their copies: race, sex, head parts and tints, the face's and the skin's textures on the loaded 3D (a dark face), worn armor and the built biped, each hand, cell, place, dead, health (an NPC's), combat and its target; each game's compass marks its friend; no strays. The same check runs after a gear change (actions), a fight and a kill (npccombat, where the non-runner also opens the killed copy's body), a cell change (away) and a death (downed) (steps/mirror.sh)"
	[move_vm]="the VM's player runs, sprints and walks (virtual pad); the host's stand-in follows, legs moving, sprinting when it does, facing its way at rest"
	[move_host]="the host's player runs, sprints and walks; the VM's stand-in of it follows the same way"
	[gait]="sneak and jump, each way: the watcher's stand-in shows it"
	[gaits]="runs, walks and sneaks left, right, back and at an angle, each way: the stand-in goes the same way, legs moving, facing as its friend does; its friend looks up and down (right stick) and its graph Pitch follows (steps/gaits.sh)"
	[jumps]="each way, on plain land (console placement): the mover walks and jumps with its virtual pad, walks up and down a steep slope, runs off a ledge and falls JUMPS_FALL units; the watcher's stand-in leaves the ground, flies and lands by its own controller, moved by the engine all the while and out of its graph's jump after, keeps to its friend's path on the slope, and is never put back on it (steps/jumps.sh)"
	[menu]="the F1 menu in both games: every page and setting (each put back), keyboard and controller; the host hosts and the VM joins its Steam friend through the menu, leaves and stops through it (steps/menu.sh)"
	[jail]="both players jailed in one hold (console player.gotojail, the arrest's own call) and let out one after the other, either first, then each alone with the other free: each gets back exactly what it was taken in with, and nobody's things change for the other (steps/jail.sh)"
	[pickpocket]="what one player picks from a living person's pockets is gone from them in the other's game while they live, which never stops, both ways (steps/pickpocket.sh)"
	[save_rejoin]="the VM saves mid-session (no stand-in in the save; each friend's stand-in stays in the world through it, exactly one in each game), leaves, rejoins, loads that save; the host ends the session and hosts again"
	[npcs]="every NPC near both players has one runner both games agree on; copies stand where their runners have them and wear their gear; a fighting NPC's copy plays its actions, a summon cast with the pad is shared, both ways; walking the road away hands NPCs over, both ways (steps/npcs.sh)"
	[npccombat]="a player's hits on a copy of an NPC the other game runs reach that game and are applied there; both show the same health; the hits kill it there, dead in both with the hitter its killer; raised, it lives in both; the runner's own kill kills the copy; a change no hit explains is set back; a creature one way, a person the other; an NPC killed while the VM is out is dead in its game when it joins again (steps/npccombat.sh)"
	[actions]="each way, the mover's hands given a sword and shield, a bow and arrows, Bound Bow, Flames and Healing, a shout (console and dev set-up, read back), and the watcher's stand-in holds each; the mover draws, swings, power attacks, blocks, bashes, looses an arrow (a conjured one too), casts from each hand and shouts with its virtual pad, and the stand-in plays each kind (an action the mover's game did that its hook never heard fails); it walks up to the watcher's player and casts, shoots and shouts at it: the stand-in does the same there, all refused, the watcher keeps its health; no shout taught to a stand-in's base (steps/actions.sh)"
	[faces]="each way, the watcher's stand-in has the mover's face: it stands on a copy of its preset with the mover's head parts, hair colour, sliders and tint layers (all of what came held, the same session face hash), its built head showing the copy's parts and hair colour, not the preset's (read from its 3D); kept with the watcher in first person; the mover's face changed (dev faces nudge) places it again with the new face, and put back with the first; the VM saves with a stand-in on a copy (its preset put back and named), loads the save alone (no stray, no copy back) and joins again; none given up (steps/faces.sh)"
	[swim]="each way, outside: the mover walks into deep water near the scene (dev swim find) with its virtual pad and swims, dives and comes up; the watcher's stand-in swims with it by the engine's own swim (its controller in the swim state and SetSwimming's bit, the swim start performed), within reach of the mover's player, at its depth with no jitter (the engine's refloats at rest), its body as drawn diving as the mover's does and level at the surface, and walks out with it; a person and a creature the mover's game runs, moved into the water, swim as copies in the watcher's game the same way, and a fish's copy is given no swim start; the swim events the mover's own graph took are said (steps/swim.sh)"
	[ride]="each way, outside: the mover's console places a plain horse by it (set-up), it aims at it and presses A to get on; at rest the watcher's stand-in of it is seated by the engine on its copy of that horse (the same mount key); it rides forward and, read each second, the stand-in stays seated in its saddle and the engine carries it (never put back by the plugin); the VM saves with a seated stand-in and leaves and joins again while the mover rides, and it is seated again; it gets off with the mover; a person the mover runs is set on a load-order horse with the console, its copy is seated on the copy of that horse and the horse goes to its rider's game, and gets off with it (steps/ride.sh)"
	[shots]="each way, the mover looses an arrow and a bolt, casts a spell of each projectile kind the load order has (missile, flame, beam, rune), dual casts and shouts with its virtual pad (console and dev set-up); its game says each shot and the watcher launches the same kind from its stand-in of it; an arrow at the watcher harms no one there; each game's launches fly on their shooter's aim, none fails and all are ended once their flight is over; the VM saves with a launch of its own lying (all ended for the save); a person each game runs casts at a stand-in (console set-up) and the other game launches it from its copy (steps/shots.sh)"
	[sit]="each way, the mover sits in a seat and works at a crafting station by its virtual pad (aimed, A); the watcher's stand-in of it is put in its copy of the same furniture by the engine's own way in, and the engine's furniture play is not sent; the VM saves with a stand-in in furniture, and the watcher goes to an interior and back while one is at the station (console placement), and it is in it again; it gets up with the mover (left stick, or B from the menu); a person the mover runs is put in a seat, a bed, a lean spot and a work spot with the console, its copy is put in the same one and gets up with it (steps/sit.sh)"
	[peace]="in each game, its stand-in of the other player is a ghost in no fight with the five hooks in; that game's player walks up to it with its virtual pad and swings a sword, casts Flames and Firebolt (console) at it: nothing lands, no bounty, no fight, no actor turns on it; a wolf placed at it (console) never picks it in 15 s, and made to fight it with the console is turned away or told to stop (steps/peace.sh)"
	[damage]="each way, the mover's player hurts its copy of an NPC the other game runs with Flames held (and what burns on), a wall, a rune, a blast, a cloak, a poisoned and an enchanted sword: both games show the same health and the NPC loses each once; a poison the player made reaches it; the NPC's fire hurts each player once, in their own game; a killing burn kills in both, the player its killer; Healing Hands heal the friend, both games showing the wound and then the same health (steps/damage.sh)"
	[npcspells]="each way, a person one game runs is armed with spells and a power (dev set-up) and the other game's copy of it, taught them by the console, holds each; a spell the copy does not know is never taught to it (lacks); the copy's summon cast from the console is refused by the effect hook, and one let through is ended by the scan; set on its runner's player, the copy plays its runner's casts (steps/npcspells.sh)"
	[pairs]="each way, the mover's player plays a kill move idle on a person the mover runs (dev set-up, as an injected attack), an NPC of the mover's on another, and the mover's player on a person the watcher runs: the mover says the pair once (and holds its copy of a victim it does not run), the watcher plays it on the stand-in and the copies (or its own NPC) and both halves take it close together, none of its events is sent as an action or said back, the victim dies once in both games (the mover's player its killer), and the actors are let go and the stand-in placed again (steps/pairs.sh)"
	[made]="each way, an NPC one game's console places by its player (a script's PlaceAtMe; nobody commands it) is shared as that game's and copied in the other where it stands; one placed in both games at one load-order NPC is one NPC (the second's own shows the first's, no copy either way); the VM saves holding them and lives, its twin a twin again; the VM leaves and the host keeps its copy of the VM's as its own, and joined again the VM's own shows that one; a quest's created alias started in both games (MADE_QUEST) is shared once (steps/made.sh)"
	[knocks]="each way, a person, a creature and the player the mover runs pushed down and a person paralysed (dev set-up, as an injected attack): the mover says it down and up, the watcher knocks its copy or stand-in the same way, holds it, keeps a paralysed copy down (and through a VM save) and lets it go, none of its events is sent as an action or said back, and a push or a paralysis spell of the mover's on its copy of the watcher's NPC is asked of the watcher, which knocks its NPC (a paralysis held until the mover says it is over), and a hold let go while down is not taken again (steps/knocks.sh)"
	[stagger]="each way, the mover's player staggers a copy of an NPC the other game runs with a power attack from its virtual pad (Unrelenting Force cast at it from the console when no blow staggers it): the stagger goes to the NPC's runner and is played there; its own NPC staggered, the other game's copy plays it; its player staggered by Unrelenting Force an NPC of its game casts at it (console), the other game's stand-in plays it; it blocks an NPC of its game set on it (left trigger held), and the blocked hit's reaction plays in the other game (none in the time is a WARN) (steps/stagger.sh)"
	[downed]="the VM's player brought to no health with the console (damageav) goes down, not dead; the host sees it down (its stand-in kneels), walks up with its pad and helps it up; both say it up, its health back, its pad moves it again; the host's player the same with the VM helping (the watch of the host's downed paused for that leg alone, only after the VM's down held, and the host's game closed if it is not up in time); the VM down again with nobody near: its time runs out, it dies and loads the save it made first, back in the session up again; the host never loads; flags as before (steps/downed.sh)"
	[forms]="(only when named) the VM's plugins in another order: it joins, and an armor each puts on is on the other's stand-in as that game's own form (steps/forms.sh)"
	[doors]="a door, a load door and a container one game locks are locked in the other, and unlocked back; a door one opens is open in the other, and after the VM loads a save or joins again; a pillar one player uses is used by their stand-in, and its script and the gates near it read the same in both; a lever that moves a gate (picked by its children=, never a trap) pulled by each moves the gate in both, and one the host pulls while the VM is away reads so once it joins again (steps/doors.sh)"
	[quests]="a shared quest neither game has started: a stage, an objective and an end one game does (completed; failed by its own failing stage) is made in the other by the session's word (its made= count and its log say so), both ways; one failed before the VM joined is failed there once it has; after the VM loads a save, joins again and the host hosts anew (its snapshot) the VM makes the session's stages; MQ101 is each player's own; no stage made moved a player (steps/quests.sh)"
	[clock]="the host's clock is the session's: its wait through midnight (as long as asked) is the VM's too (the date rolled over, the day count moved with the hours); the VM's own wait runs untouched, its menu shuts by itself, and it is undone once after it, the host's clock never moving; the host's timescale is the VM's, the VM's own goes into its save (read back after a load) and comes back when it leaves; a rejoin and a load line it up again; outside, the host's weather is the VM's (held against its climate), inside a walled city's walls or outside them, the VM's weather spell is the host's sky until it is dispelled and the host's is the VM's, and no weather override is left (steps/clock.sh)"
	[jobs]="a radiant job and a shared quest the host's game starts run in the VM's as the host's run, their aliases holding the host's references (given by the start there for the run, not forced after, its log says so); jobs with a location, by conditions or by the Story Manager's event, run there at the host's location; their stages go both ways; the host's stop of the job stops it in the VM, begun again it is a new run there too, and a VM that joins again takes it; a job its last stage ends in the host has that stage made in the VM before it stops there; a job a VM's load brings back for a run now over is stopped there; a radiant job the VM starts stays its own (steps/jobs.sh)"
	[newgame]="(only when named: the opening saves by itself) both games at the main menu; the host opens a new game together through the F1 menu, the VM joins and says ready through its menu, the host starts; each game starts its own new game for one run and plays its own opening apart from the session's world; the VM out first (MQ101 900, set-up) leaves the host's opening alone; both out, one world; the mirror check after; both coc'd back (steps/newgame.sh)"
	[jobsreset]="the host's world new mid-job (its game to the main menu (the dev command mainmenu), then coc; no save loaded): the VM stops the radiant job it ran for the host's run, which that world does not have; last before final (steps/jobs.sh)"
	[loot]="gold and a dagger one player puts into or takes from a container are so in the other's copy, both ways; a book stays its player's own; after the VM loads a save and joins again its copy is the session's; a Take All empties the other's copy of what was taken; a living creature's inventory is its own, a put into a body waits in the other game until it dies there too; the body of an NPC the host's game made as it ran (a spawn) can be searched in the VM's copy, and what is put in or taken out is so in both (steps/loot.sh)"
	[drops]="gold and a dagger one player drops lie in the other's world as a copy blocked from activation, the dropper's own item swapped out of its world; the player who takes it (once with the pad, its crosshair on the copy) has it and it lies in neither, both ways; two taking at once give it to one; the dropper leaving takes what still lies there back to their world, and it does not lie there again once they are back; a save from before a drop, loaded, takes it back from the session; one from before a take gives it back (steps/drops.sh)"
	[engine]="the move legs again with each friend moved by the game's own movement step (standins move on), then off again (steps/engine.sh)"
	[talk]="one player talks with an NPC (walks up, a) and the other, near, sees each line in its subtitle area or as a notice (the same line: a hash of its text) and hears the NPC's recording where its game has sound, the greeting, a topic picked (on counters of its own) and its answer, both ways; a talk's start never sends the line left up from before; one player at a time talks with an NPC: a friend using it is told no and its menu shut (steps/talk.sh)"
	[rewards]="a quest's reward a conversation gives reaches every player once: at the Skyforge (coc, C02 set to 200 by the host's console), each way the talker picks Eorlund's weapon with the pad (the host the sword, the VM the dagger); the talker's game says it (C00's reward) and the other's player is given it once, the talker never again; the weapons taken back and C00's GotWeaponReward reset after (steps/rewards.sh)"
	[claws]="a mechanism whose script checks its user's items (wants=) works for a friend: the VM, given the item, uses it and the host's stand-in makes the use holding the item lent, given back after; what the use did (its animations, the references it enabled or disabled) reads the same in both, nothing played twice; the reverse with the VM saving while it lends (taken back first); a pillar whose use the watcher refuses has what it did made there, both ways (steps/claws.sh)"
	[pickups]="a loose item one player takes (walked up to, activated) goes out of the other's world (disabled), both ways; a book stays each player's own, both ways; (the VM saves, loads and rejoins) a save from before the other's take, loaded, has it out again; one from before our own take has it back, ours to take again (never sent our own); a player who joins again hears what was taken while away; a flora and a tree one player harvests read harvested in the other's and show what the harvester's 3D shows, both ways, and in a save loaded out of the session (steps/pickups.sh)"
	[traps]="a one-shot trap (a tripwire, a breakaway floor) one player walks through (real movement, god mode on) is spent in the other's world, both ways; (the VM saves, loads and rejoins) a save from before the other set one off, loaded, has it spent again; one from before our own has it armed again, never sent its own; a player who joins again hears what went off while it was away; a bear trap one player snaps shut and sets open (an activation) is so in the other's, both ways, never sent as a mechanism's use; a magic trap's soul gem one player takes is disarmed in the other's (its trap stops), both ways; the other's game hears and makes each word and never tells a friend's stand-in's set-off as its own (steps/traps.sh)"
	[away]="each player goes far away and comes back: its friend stands there once, the old stand-in sent out (steps/away.sh)"
	[reconnect]="each game in turn stands still past the time after which the other takes it for gone: the friend comes back into the session by itself as the same player, once, and states flow again; one who left stays out (steps/reconnect.sh)"
	[swimprobe]="a probe of swimming as a player swims, opt-in: each way, both at the river by Riverwood's bridge, the swimmer's console gives it a companion (Lydia placed, a teammate, its follower); the swimmer walks into the river, swims about 20 s and walks out, both games read each second; the watcher's stand-in of the swimmer and copy of the companion swim within 2 s of their own, within 300 u of them, and leave the swim on the bank (steps/swimprobe.sh)"
	[loadprobe]="a probe: LOADPROBE_TRIPS trips both games make together; before them, with LOADPROBE_IDLE=1, the host loads (coc to big exteriors, fast travels away, each followed by a coc back) while the VM idles joined; after them, with LOADPROBE_APART=1, the same with the VM out of the session; the VM's main thread watched after each load for a stall (steps/loadprobe.sh)"
	[bring]="the host brings the VM with Bring my friends (dev bring, as the key): from far outside, into an interior and out of one, the VM arriving within 2048 u; a second ask inside the cooldown waits; with the VM's menu open it is refused as busy, the reason reaches the host and the VM stays put (steps/bring.sh)"
	[travel]="one player fast travels (the game's own Game.FastTravel) to a marker both maps have and the other, near, is offered the trip and takes it with the follow key (pressed on its keyboard): both arrive there with their stand-ins, both ways; one player rides Whiterun's carriage (talks with the driver, picks the topic and a destination with the pad) and the other follows it the same way (steps/travel.sh)"
	[maps]="a place one player discovers (the VM by walking to it, the host by the game's AddToMap) is discovered and fast-travelable on the other's map, both ways; each friend is drawn on the other's compass at their bearing, named over their head with the crosshair on them, on the world map (m) and the local map (l), and at the way in once inside (steps/maps.sh)"
	[final]="both games still up, no stray stand-ins, the plugin logs (errors, privacy), a bug report each (dev report: the plugin log in it, no Windows user or computer name, Steam id or address), the host never saved or loaded, no crash"
)
STEPS="preflight world menu join see mirror move_vm move_host loadprobe travel gait gaits jumps save_rejoin npcs npccombat actions faces swim ride shots sit peace damage npcspells pairs made knocks stagger downed forms doors quests jobs clock loot pickpocket jail drops engine talk rewards claws pickups traps away reconnect bring maps swimprobe jobsreset final"
# Steps that need the two games in one session; the state guard puts them back in one first (smoke.sh run()).
SESSION_STEPS="see mirror move_vm move_host gait gaits jumps save_rejoin npcs npccombat actions faces swim ride shots sit peace damage npcspells pairs made knocks stagger downed forms doors quests jobs clock loot pickpocket jail drops engine talk rewards claws pickups traps away reconnect travel bring maps loadprobe swimprobe jobsreset"
# Steps a run makes only when --only names them: they change a game's files for a while (each puts them back, and the
# set-up heals what a run that died left), which the maintainer agrees to before they run by default.
OPTIN_STEPS="forms swimprobe newgame"

# --- small readers ---------------------------------------------------------------------------------------------
# wait_until <seconds> <command...>: until the command succeeds, every second. Bounded by the clock too, at twice the
# seconds and half a minute: a check against a game that died answers nothing only after its dev channel's tries time
# out (some 16 s through the VM's tunnel), and gate030n's `wait_until 90 in_world vm` after the VM crashed took 13
# minutes. The count of tries still bounds it where sleep does nothing (the self-tests).
wait_until() {
	local t=$1 i start=$SECONDS; shift
	for ((i = 0; i < t; i++)); do
		"$@" && return 0
		[ $((SECONDS - start)) -ge $((2 * t + 30)) ] && return 1
		sleep 1; [ $((i % 30)) = 29 ] && lock_keepalive
	done
	"$@"
}
# strays_in_world <strays reply>: how many of the actors it lists that are not "ours" nor "held" (a friend's stand-in on its
# way out left for the game to take with its detached cell, Retire::MayTouch; the mod counts it in held=, not strays=) are
# in the world: with a handle, a cell or 3D. One with none of them is an object the game has not freed yet (a cell's
# unloading, SE 1.7.104 +2DC620).
strays_in_world() { grep -oE '[0-9A-F]{8}\([^)]*\)' <<<"$1" | grep -vE '\((ours|held),' | grep -cvE 'handle=0,cell=0+,attached=0,3d=0,'; }
# expect_no_strays <label> <who>: none within STRAYS_WAIT; the whole reply is kept when there is one. What is left only as
# an object out of the world is a WARN; a reply that does not say is a FAIL.
STRAYS_WAIT=${STRAYS_WAIT:-20}
_no_strays() { [ "$(field strays "$(dc "$1" strays)")" = 0 ]; }
expect_no_strays() {
	wait_until "$STRAYS_WAIT" _no_strays "$2"
	local r n; r=$(dc "$2" strays); n=$(field strays "$r")
	if [ "$n" = 0 ]; then pass "$1" 0
	elif is_num "$n" && [[ $r == *"handle="* ]] && [ "$(strays_in_world "$r")" = 0 ]; then warn "$1" "out of the world, not freed yet: $r"
	else fail "$1" "$r"; fi
}
in_world() {
	local w; w=$(dc "$1" where); [[ $w == cell=* ]] && [[ $w == *" modal=0"* ]] || return 1
	awards_loaded "$1" || return 1
	[ ! -e "${A_OUT:-}/encounters-again-$1" ] || { rm -f "$A_OUT/encounters-again-$1"; encounters_off "$1" "its load"; }
	return 0
}
# Menus a player works in, that the pad's B shuts (names as `where` lists them, spaces as _). B with none of them up is
# not "nothing": in the world it opens the Tween Menu (skills, items, map, magic), and a press of another button then
# goes to that menu, not to the player (the pickpocket step's "stands up again": B after the pockets had shut).
WORK_MENUS='TweenMenu|ContainerMenu|Dialogue_Menu|InventoryMenu|MagicMenu|StatsMenu|MapMenu|Journal_Menu|BarterMenu|GiftMenu|FavoritesMenu|Lockpicking_Menu|Book_Menu|Training_Menu|Sleep/Wait_Menu|Crafting_Menu|MessageBoxMenu|Console'
# menu_up <where reply>: a menu the player works in is open, or a modal one
menu_up() { [[ $1 == *" modal=1"* ]] || grep -qE "menus=([^ ]*,)?($WORK_MENUS)(,| |$)" <<<"$1"; }
# shut_menus <who>: B, a second apart, while such a menu is up (never with none: see WORK_MENUS); 1 when one stays up
shut_menus() {
	local i
	for i in 1 2 3 4; do
		menu_up "$(dc "$1" where)" || return 0
		dc "$1" 'pad button b' >/dev/null; sleep 1
	done
	! menu_up "$(dc "$1" where)"
}
# save_ready <who> <check name>: that game's engine would save now: its work menus shut first (shut_menus), then its own
# check (`cansave`, SaveCheckRules). A save the engine refuses runs from the console all the same, shows only "You cannot
# save right now." and writes nothing (gate070432's VM: made's and jobs' saves under a Dialogue Menu B did not shut, read
# as the mod's), so a refusal is the rig's: RIG, and no save tried. A reply that is no verdict (a fake without `cansave`)
# lets it go on. 1 when refused.
save_ready() {
	local can
	shut_menus "$1" >/dev/null 2>&1 || true
	can=$(dc "$1" cansave)
	[[ $can == can=0* ]] || return 0
	rig_fault state "$2" "$can: the engine would refuse the save, so it is not tried"
	return 1
}
# sneaks <where reply>: the engine says its player sneaks (flags= bit 0: LocalPlayer's Actor::IsSneaking, the state the
# game's own code reads, as TESNPC::Activate +3C05C0 does through +3CCAA0, where a sneak's activation of a person opens
# their pockets and never a talk)
sneaks() { local f; f=$(field flags "$1"); [[ $f =~ ^0x[0-9a-fA-F]+$ ]] && (((f & 1) != 0)); }
# stand_up <who>: that game's player stands, by real input: its menus shut first (a press in a menu goes to the menu),
# then the left stick clicked (sneak is a toggle on it), read again from the engine's flag 1.5 s after each click, so a
# click that took is never undone by the next. 1 when it still sneaks (or a menu stayed up).
stand_up() {
	local i
	shut_menus "$1" || return 1
	for i in 1 2 3; do
		sneaks "$(dc "$1" where)" || return 0
		dc "$1" 'pad button ls 150' >/dev/null; sleep 1.5
	done
	! sneaks "$(dc "$1" where)"
}
# stand_why <who>: its sneak and menus, for a rig fault's reason
stand_why() { dc "$1" where | grep -oE '(flags|graphSneak|menus|modal)=[^ ]*' | tr '\n' ' '; }
pos_of() { xyz 'pos=' "$(dc "$1" where)"; }               # "x y z" of that game's player
standin_at() { xyz ' at=' "$(dc "$1" standins)"; }         # "x y z" of that game's stand-in of its friend
# placed <who>: that game's stand-in of its friend is in the world now: it has a form id and a place. The reply's placed=
# is not that: it counts the placements and never goes down (2 after a save took the stand-in out and placed it again),
# and a stand-in taken away reads standin=00000000 at=none with its count unchanged.
placed() { placed_in "$(dc "$1" standins)"; }
placed_in() { local id; id=$(field standin "$1"); [[ $id =~ ^[0-9A-F]{8}$ ]] && [ "$id" != 00000000 ] && [[ $(field at "$1") == \(* ]]; }
placements() { field placed "$(dc "$1" standins)"; }      # how many times that game placed a stand-in of its friend
# gone_in <standins reply>: no friend, no stand-in, and every stand-in sent out of the world is deleted. leaving= counts
# the deleted ones too, which the game holds until it frees them (minutes, on the rig): leaving=0 does not come soon. What
# must be 0 is the rest: leaving minus deleted (those still waiting for their disable, and those disabled and not yet
# deleted, the "(disabled=" count).
# A stand-in whose cell is not attached (held=) is out of sight: the mod leaves it to the game, which takes it with its
# cell (Retire::MayTouch, the crash at the coc); it counts as gone.
gone_in() {
	local l d h; l=$(field leaving "$1"); d=$(sed -n 's/.* deleted=\([0-9]*\)[ )].*/\1/p' <<<"$1" | head -1)
	h=$(sed -n 's/.* held=\([0-9]*\)).*/\1/p' <<<"$1" | head -1); is_num "$h" || h=0
	[ "$(field players "$1")" = 0 ] && [ "$(field standins "$1")" = 0 ] && is_num "$l" && is_num "$d" && [ "$l" -eq $((d + h)) ]
}
# space_in <where reply>: the space a player is in, "world <id>" outside, "cell <id>" inside (every interior reads
# world=00000000, so two interiors are told apart by their cell); empty when not in the world
space_in() { local w; [[ $1 == cell=* ]] || return 0; w=$(field world "$1"); if [ "$w" = 00000000 ]; then echo "cell $(field cell "$1")"; else echo "world $w"; fi; }
# coc_to <who> <cell> [<s>]: that player put in that cell (console placement, the caller says it) and read there with no box open
# (places.sh), <s> given to the load to begin; arrive: the reading alone, once a coc was sent. 1 when not, ARRIVE_WHY saying why
# (a variable, not a print: in_world may stop the run, which a $( ) would hide). A coc to no cell answers "ran" too.
ARRIVE_WHY=""
_there() { in_world "$1" && is_at "$2" "$(dc "$1" where)"; }
arrive() {
	ARRIVE_WHY=""
	[ -n "$(place_row "$2")" ] || { ARRIVE_WHY="$2 has no row in places.sh: whether the $1 got there can't be told"; return 1; }
	wait_until 90 _there "$1" "$2" && return 0
	ARRIVE_WHY="the $1 is not in $2 with no box open: $(dc "$1" where | cut -c1-120)"; return 1
}
coc_to() {
	local r; r=$(dc "$1" "console coc $2")
	coc_may_run "$r" || { ARRIVE_WHY="the $1's console refused coc $2 ('$r')"; return 1; }
	sleep "${3:-3}"; arrive "$1" "$2"
}
# angle_diff <a> <b>: the angle between two headings in radians (0 to pi), 3 decimals; empty when either is not a number
angle_diff() { is_num "$1" && is_num "$2" || return 0; awk -v a="$1" -v b="$2" 'BEGIN{pi = atan2(0, -1); d = a - b; d -= 2 * pi * int(d / (2 * pi)); if (d < 0) d += 2 * pi; if (d > pi) d = 2 * pi - d; printf "%.3f\n", d}'; }
# facing <check> <watcher>: at rest, the watcher's stand-in faces the way its friend faces (both read now)
facing() {
	local a b; a=$(field heading "$(dc "$2" standins)"); b=$(field heading "$(dc "$(other "$2")" where)")
	expect_le "$1" "$(angle_diff "$a" "$b")" "$LIMIT_HEADING" "rad (the stand-in ${a:-none}, its friend ${b:-none})"
}
# The frame rate. The plugin's tick runs at most once a frame (and every 16 ms at most), so a game drawing few frames
# (its display asleep, its machine starved) ticks few times: its stand-ins lag and its walks stutter, and a step's
# timing checks would measure the rig, not the mod. _now_ns is the clock (the self-test fakes it).
_now_ns() { date +%s%N; }
# tick_rates: "host=N vm=N", each game's ticks a second over about 3 s (a value is empty when that game gives none)
tick_rates() {
	local w t b out="" ; declare -A a0 t0
	for w in host vm; do t=$(_now_ns); a0[$w]=$(field ticks "$(dc $w status)"); t0[$w]=$(( (t + $(_now_ns)) / 2 )); done
	sleep 3
	for w in host vm; do
		t=$(_now_ns); b=$(field ticks "$(dc $w status)"); t=$(( (t + $(_now_ns)) / 2 ))
		out+="$w=$(is_num "${a0[$w]}" && is_num "$b" && awk -v a="${a0[$w]}" -v b="$b" -v s="$(( t - t0[$w] ))" 'BEGIN{if (s > 0) printf "%.0f", (b - a) / (s / 1e9)}') "
	done
	echo "${out% }"
}
# guard_rate <step>: both games tick at least $MIN_TICK_RATE a second; a slower one is a rig fault not healed (it is
# told, never put right: the machine's power settings are not the harness's to change) and the step is not run
guard_rate() {
	local rates w r
	rates=$(tick_rates)
	for w in host vm; do
		r=$(field $w "$rates")
		if ! is_num "$r"; then rig_broken game "state before $1: $w ticks" "its status gives no ticks"; return 1; fi
		if [ "$r" -lt "$MIN_TICK_RATE" ]; then
			rig_unhealed state "state before $1: $w frame rate" "$w runs at $r ticks/s, under $MIN_TICK_RATE (its display asleep? the machine starved?): the step's timing checks would measure the rig"
			return 1
		fi
	done
	return 0
}
welcomed() { local s; s=$(dc "$1" 'session status'); [ "$(field welcomed "$s")" = 1 ] && [ "$(field connection "$s")" = up ]; }
joined_both() {
	welcomed vm && [ "$(field players "$(dc host 'session status')")" -ge 1 ] 2>/dev/null || return 1
	[ "$JOIN" = url-first ] && [ -n "${JOIN_MARK:-}" ] && [ ! -e "$JOIN_MARK" ] && : > "$JOIN_MARK"   # the first session: dev from now on
	return 0
}
still() { dc "$1" 'walkto stop' >/dev/null; dc "$1" 'pad off' >/dev/null; }

# ---- a walk up to a reference, round what stands in the way (pickups, traps) ------------------------------------------
# walk_up <who> <ref> <near> <distfn> [timeout s] [tries] [radius]: that game's player walks up to the reference (real movement,
# never placed) until <distfn> <who> <ref> prints a distance within <near> (the reach the step's use is measured by). The
# first walk is path_to's (below): on the navmesh by the engine (pathto), then the pad's walkto with the time left. walkto
# steers straight at its target, so a counter, a table, a rock or a wall stops it ("stuck": no ground gained for 4 s):
# each walk that ends short is followed by a side step (walkto x y: 250 u across the line to the reference, left then
# right in turn, from where the player stands; `ref <ref>` gives where it lies) and a walkto again, slower, up to <tries>
# walks (none when it is within <near> already). A walk ends <radius> u off (default 60% of <near>, 40 to 90): a
# kneeling or wide target stops a walk further out than 90 (f14: a downed stand-in, stuck 150 u off). 0 once within
# <near>; 1 when not. WALK_END says how the last walk ended (its status) and WALK_DIST how far the
# player stood after it, for the caller's RIG.
WALK_SIDESTEP=${WALK_SIDESTEP:-250}
WALK_END=""; WALK_DIST=""
# walk_wait <who> <s>: waits for that game's walk to end (at most s, and a little over); WALK_END its status
walk_wait() { local k st=""; for ((k = 0; k < $2 * 2 + 4; k++)); do st=$(dc "$1" walkto); [[ $st == "not walking"* ]] && break; sleep 0.5; done; WALK_END=${st#not walking; }; [[ $WALK_END == *stuck* ]] && WALK_END="$WALK_END ($(held_by "$1"))"; still "$1"; sleep 1; }
# walk_side <px> <py> <tx> <ty> <d> <side 1|-1>: the point d units across the line from the player (px,py) to the target
# (tx,ty), to its left (1) or right (-1), a quarter of d on toward the target, as whole units; nothing with no line
walk_side() { awk -v px="$1" -v py="$2" -v tx="$3" -v ty="$4" -v d="$5" -v s="$6" 'BEGIN { dx = tx - px; dy = ty - py; l = sqrt(dx * dx + dy * dy); if (l < 1) exit 1; ux = dx / l; uy = dy / l; printf "%d %d\n", px - uy * d * s + ux * d / 4, py + ux * d * s + uy * d / 4 }'; }
# walk_at <reply with at=(x,y,z)> / walk_pos <where reply with pos=(x,y,z)>: "x y z"
walk_at() { sed -n 's/.*at=(\([-0-9.]*\),\([-0-9.]*\),\([-0-9.]*\)).*/\1 \2 \3/p' <<<"$1" | head -1; }
walk_pos() { sed -n 's/.*pos=(\([-0-9.]*\),\([-0-9.]*\),\([-0-9.]*\)).*/\1 \2 \3/p' <<<"$1" | head -1; }
walk_up() {
	local who=$1 ref=$2 near=$3 distfn=$4 timeout=${5:-40} tries=${6:-4} radius=${7:-} n r rc p t to side=1
	WALK_END=""; WALK_DIST=""
	[ -n "$radius" ] || radius=$(awk -v n="$near" 'BEGIN { r = int(n * 0.6); if (r > 90) r = 90; if (r < 40) r = 40; print r }')
	WALK_DIST=$("$distfn" "$who" "$ref")
	is_num "$WALK_DIST" && awk -v d="$WALK_DIST" -v n="$near" 'BEGIN { exit !(d >= 0 && d <= n) }' && { WALK_END="near already"; return 0; }
	still "$who"; dc "$who" "lookat stop" >/dev/null
	for ((n = 1; n <= tries; n++)); do
		if [ "$n" = 1 ]; then
			# The first on the navmesh (path_to: pathto, then walkto with the time left); the side steps' after with the pad.
			rc=0; path_to "$who" "$ref" 0.6 "$radius" "$timeout" || rc=$?
			WALK_END=$PATH_END
			[ "$rc" = 2 ] && return 1
			still "$who"; sleep 1
		else
			r=$(dc "$who" "walkto $ref 0.4 $radius $timeout")
			[[ $r == walking* ]] || { WALK_END="walkto replied '$r'"; return 1; }
			walk_wait "$who" "$timeout"
		fi
		WALK_DIST=$("$distfn" "$who" "$ref")
		is_num "$WALK_DIST" && awk -v d="$WALK_DIST" -v n="$near" 'BEGIN { exit !(d >= 0 && d <= n) }' && return 0
		[ "$n" = "$tries" ] && break
		# Short of it: a side step round what stopped the walk, then the walk again.
		read -r p <<<"$(walk_pos "$(dc "$who" where)")"; read -r t <<<"$(walk_at "$(dc "$who" "ref $ref")")"
		# shellcheck disable=SC2086
		if [ -n "$p" ] && [ -n "$t" ] && to=$(walk_side ${p% *} ${t% *} "$WALK_SIDESTEP" "$side"); then
			r=$(dc "$who" "walkto $to 0.5 40 10")
			[[ $r == walking* ]] && walk_wait "$who" 10
		fi
		side=$((-side))
	done
	return 1
}

# ---- a walk on the navmesh first (pathto), the pad's after (walkto) -------------------------------------------------
# path_to <who> <target> [speed] [radius] [timeout s]: that game's player goes to the target, a reference (hex) or a point
# ("x y z", or "x y": z where the player stands), by real movement only. First `pathto`: the engine walks our player on
# the navmesh as it walks an NPC (src/game/PathTo.h: AI-driven on a Travel package), round a counter, a rock or a house,
# where walkto's straight line stops. A pathto that does not arrive (refused, by a plugin without it too; stuck; out of
# time; the player taken back) is followed by the pad's `walkto` straight on, with the time left (PATH_MIN_PAD s at the
# least). It waits for the walk's end, and stops a walk past its time. 0 when a walk arrived (within the radius on the
# ground), 1 when it walked but ended short, 2 when neither would start. PATH_HOW says which walk ended it (pathto |
# walkto), PATH_END how (that walk's last line, "not walking; last: " cut), or both replies when neither started. The
# caller's own checks (how near it needs to be) stay its own.
PATH_MIN_PAD=${PATH_MIN_PAD:-5}
# PATH_ENGINE=1 lets path_to try the engine's pathto first. Off: an AI-driven player is the engine moving it, not a player's
# input, and after pathto walks (f13b, f14) both games read nothing under the crosshair and the vm's pad moved no one;
# the pad's walkto (every walk through f12) is what a player does.
PATH_ENGINE=${PATH_ENGINE:-$([ "${VM_SSH:-}" = selftest-no-vm ] && echo 1 || echo 0)}  # the self-tests keep both paths tried
PATH_END=""; PATH_HOW=""
# path_wait <who> <pathto | walkto> <s>: waits for that game's walk to end (at most s, and a little over; stopped then);
# PATH_END its last line, "not walking; last: " cut
path_wait() {
	local k st=""
	for ((k = 0; k < $3 * 2 + 4; k++)); do st=$(dc "$1" "$2"); [[ $st == "not walking"* ]] && break; sleep 0.5; done
	[[ $st == "not walking"* ]] || { dc "$1" "$2 stop" >/dev/null; st=$(dc "$1" "$2"); }
	st=${st#not walking; }; PATH_END=${st#last: }
	[[ $PATH_END == stuck* ]] && PATH_END="$PATH_END ($(held_by "$1"))"
	return 0
}
path_to() {
	local who=$1 target=$2 speed=${3:-0.6} radius=${4:-80} timeout=${5:-40} start=$SECONDS r xy left refused z
	local -a w
	PATH_END=""; PATH_HOW=""
	timeout=${timeout%.*}
	read -ra w <<<"$target"
	xy=$target
	if [ "${#w[@]}" -ge 2 ]; then
		xy="${w[0]} ${w[1]}"
		if [ "${#w[@]}" = 2 ]; then z=$(pos_of "$who"); target="$xy ${z##* }"; fi
	fi
	if [ "$PATH_ENGINE" = 1 ]; then r=$(dc "$who" "pathto $target $speed $radius $timeout"); else r="pathto off (PATH_ENGINE=0)"; fi
	if [[ $r == pathing* ]]; then
		PATH_HOW=pathto; path_wait "$who" pathto "$timeout"
		[[ $PATH_END == arrived* ]] && return 0
		say "path_to: $who: pathto $target ended short ($(cut -c1-120 <<<"$PATH_END")): walkto on"
	else
		refused="pathto replied '$(cut -c1-120 <<<"$r")'"
	fi
	left=$((timeout - (SECONDS - start))); [ "$left" -ge "$PATH_MIN_PAD" ] || left=$PATH_MIN_PAD
	r=$(dc "$who" "walkto $xy $speed $radius $left")
	if [[ $r != walking* ]]; then
		[ -n "$PATH_HOW" ] && return 1  # the pathto's end stands
		PATH_END="$refused; walkto replied '$(cut -c1-120 <<<"$r")'"; return 2
	fi
	PATH_HOW=walkto; path_wait "$who" walkto "$left"
	[[ $PATH_END == arrived* ]] && return 0
	return 1
}

# ---- no player is ever downed in a run ------------------------------------------------------------------------------
# A player brought to 0 health in a session is downed (src/game/Downed.h): helped by nobody in DownRules::BLEED_OUT
# (45 s) they die, and the host's death loads a save, which a run must never do. Every step that lets an NPC, a spell or
# a fight hurt a player gives that player PLAYER_SHIELD health first (shield_on) and takes it back after (shield_off),
# and the watch below stops the run at once if a player went down all the same.
PLAYER_SHIELD=${PLAYER_SHIELD:-5000}
DOWN_WATCH_EVERY=${DOWN_WATCH_EVERY:-2}   # s: how often the watch reads the host's `downed`
# shield_on <who> [<points>]: that player given that much more health (PLAYER_SHIELD) from its console; the reply ("ran")
# shield_on/shield_off are counted per game (SHIELD_GIVEN): shield_off takes back only a shield this run gave and has
# not taken back. In f13 a leg that gave one game its shield took back both games' at its put-back, and the host lost
# 5000 it was never given (100 -> -4900, downed by the rig's own set-up).
# Every health a step gives a player goes through here (2026-12-22: npcs and npccombat gave 5000 of their own, nothing took
# it back, and the host's player grew to about 60,000). Never call shield_on inside $(...): the count would be the
# subshell's. Its reply is in SHIELD_SAID as well: `shield_on "$w" >/dev/null; [ "$SHIELD_SAID" = ran ]`. One the console
# refused ("error...") gave nothing and is not counted.
declare -A SHIELD_GIVEN=()
SHIELD_SAID=""
shield_on() {
	SHIELD_SAID=$(dc "$1" "console player.modav health ${2:-$PLAYER_SHIELD}")
	[[ $SHIELD_SAID == error* ]] || { SHIELD_GIVEN[$1]=$(( ${SHIELD_GIVEN[$1]:-0} + 1 )); SHIELD_POINTS[$1]="${2:-$PLAYER_SHIELD} ${SHIELD_POINTS[$1]:-}"; }
	echo "$SHIELD_SAID"
}
declare -A SHIELD_POINTS=()   # each player's shields still on, the last given first
# shield_off <who> [<points>]: given back, its wounds healed first: current health is base + modifier - damage, so taking
# the modifier back from a hurt player could leave it at 0 or below, downed (peace.sh's pc_health_back). restoreav heals
# no more than the damage there is. Without <points>: as many as the last one given had.
shield_off() {
	local n=${2:-} p=${SHIELD_POINTS[$1]:-}
	if [ "${SHIELD_GIVEN[$1]:-0}" -le 0 ]; then say "shield: the $1's player has no shield of ours to take back (none given, or taken back already)"; return 0; fi
	SHIELD_GIVEN[$1]=$(( SHIELD_GIVEN[$1] - 1 ))
	[ -n "$n" ] || n=${p%% *}; [ -n "$n" ] || n=$PLAYER_SHIELD
	# off the list: the first of that size
	p=" $p"; SHIELD_POINTS[$1]=${p/ $n / }; SHIELD_POINTS[$1]=${SHIELD_POINTS[$1]# }
	dc "$1" "console player.restoreav health $((n * 2))" >/dev/null
	# a load since shield_on (shots_save's VM loads its save alone) can leave a player without the shield: its maximum is
	# then the base, and taking the shield back from it left the player at base - shield, downed by the rig itself
	# (0.3.0 rc run, 01:37:45: "5000.0 by 00000000 (nobody blow), health -4900.0 after"). Its `actions` hp=<now>/<max>.
	local m; m=$(dc "$1" actions | grep -o 'hp=[0-9.]*/[0-9.]*' | head -1 | cut -d/ -f2 | cut -d. -f1)
	if is_num "$m" && [ "$m" -le "$n" ]; then
		say "shield: the $1's player's most health is $m, without our $n (a load since it was given): not taken back"; return 0
	fi
	is_num "$m" || warn "shield: the $1's player's most health, read before its shield is taken back" "its \`actions\` gave no hp=<now>/<max>: taken back unchecked (a load since it was given would leave it downed)"
	dc "$1" "console player.modav health -$n" >/dev/null
}
# shields_settle <step>: after a step, both games: a shield it left on (it stopped early) is taken back, and said
shields_settle() {
	local w
	for w in host vm; do
		[ "${SHIELD_GIVEN[$w]:-0}" -gt 0 ] || continue
		say "shield: $1 ended with ${SHIELD_GIVEN[$w]} still on the $w's player: taken back"
		while [ "${SHIELD_GIVEN[$w]:-0}" -gt 0 ]; do shield_off "$w"; done
	done
}
# shield_sum <file>: for the self-tests, whose dc writes "<who> <command>" lines: what was given in all, and what is left on
# each player: "given=<points> host=<left> vm=<left>"
shield_sum() { awk '$2 == "console" && $3 == "player.modav" && $4 == "health" { s[$1] += $5; if ($5 > 0) g += $5 } END { printf "given=%d host=%d vm=%d\n", g, s["host"], s["vm"] }' "$1"; }
# foes_off <who>: no NPC that game runs is left fighting its player. Each one in combat (`npcs list`: role=run combat=1)
# whose combat target is that game's player (`npcs <local>`: targetsUs=1) is taken out of the fight (`stopcombat`,
# set-up) and said; FOES_OFF is how many. A step that set one NPC on a player (startcombat) and stopped only that one
# leaves those who joined its fight (its friends of the town) on the player, unshielded: in the f6 run the VM's
# Riverwood people shot its player down after the ride step's save, and again after the load of that save.
FOES_OFF=0
foes_off() {
	local who=$1 id ids names=""
	FOES_OFF=0
	ids=$(dc "$who" 'npcs list' | awk 'BEGIN { RS = " [|] " } NR > 1 && / role=run / && / combat=1/ { for (i = 1; i <= NF; i++) if ($i ~ /^local=/) { sub(/^local=/, "", $i); print $i } }')
	for id in $ids; do
		[ "$(field targetsUs "$(dc "$who" "npcs $id")")" = 1 ] || continue
		dc "$who" "console $id.stopcombat" >/dev/null
		FOES_OFF=$((FOES_OFF + 1)); names="$names $id"
	done
	[ "$FOES_OFF" -gt 0 ] && say "set-up (console): $FOES_OFF NPC(s) the $who runs still fought its player: out of the fight (stopcombat):$names"
	return 0
}
# down_phase <downed reply>: our player's phase (Downed::Describe: up, down, gettingUp, bledOut); down_now: down or bled out
down_phase() { field phase "$1"; }
down_now() { case $(down_phase "$1") in down | bledOut) return 0 ;; esac; return 1; }
# down_watch <the run's pid> <flag file>: in the background for the whole run (smoke.sh), every DOWN_WATCH_EVERY s, the
# host's `downed`. Our player down there: the reply goes into the flag file, the host's game is closed before its
# bleed-out ends (no help comes in a run: its death would load a save; down_close_host), and the run is sent TERM (its
# trap stops it as rig broken, down_stopped). Ends with the run, or once <flag file>.off exists (the restore). A pause of
# the downed step's (down_pause, below) holds it off for that step's own down while it is still safe.
down_watch() {
	local r
	while kill -0 "$1" 2>/dev/null && [ ! -e "$2.off" ]; do
		r=$(dc host downed)
		if down_now "$r" && ! down_paused "$2" "$r"; then
			printf '%s\n' "$r" > "$2"
			down_close_host
			kill -TERM "$1" 2>/dev/null
			return 0
		fi
		command sleep "$DOWN_WATCH_EVERY"
	done
}
down_close_host() { bash "$RIG/start.sh" stop --ours --host-only >/dev/null 2>&1; }
# The downed step (steps/downed.sh) downs the host's player on purpose, once, while the VM's walks up to help it. For
# that leg alone it pauses the watch (down_pause): a pause file beside the flag, with its own end time (at most
# DOWN_PAUSE_MOST s). The watch holds off only while the pause has not ended AND the host's player is still down with
# more than DOWN_PAUSE_MARGIN s of its bleed-out left: a bled-out player, or one near the end of its time, stops the run
# as ever (its death would load a save). smoke.sh's run() ends any pause after every step (down_resume), so a pause
# never outlives the step that made it and no other step runs under it. Outside a whole run (no DOWN_FLAG) both do
# nothing.
DOWN_PAUSE_MOST=${DOWN_PAUSE_MOST:-90}       # s: a pause ends by itself this long after it began, at most
DOWN_PAUSE_MARGIN=${DOWN_PAUSE_MARGIN:-12}   # s: a paused watch acts all the same once the bleed-out has this little left
_now_s() { date +%s; }
# down_pause <step> [<s>]: the watch holds off for that step's down of the host's player, s at most (DOWN_PAUSE_MOST)
down_pause() {
	[ -n "${DOWN_FLAG:-}" ] || return 0
	local s=${2:-$DOWN_PAUSE_MOST}
	is_num "$s" && [ "$s" -le "$DOWN_PAUSE_MOST" ] || s=$DOWN_PAUSE_MOST
	printf '%s %s\n' "$(( $(_now_s) + s ))" "$1" > "$DOWN_FLAG.pause"
	say "the watch of the host's downed paused for $1 (at most $s s, never past $DOWN_PAUSE_MARGIN s before a bleed-out ends)"
}
# down_resume: the watch acts again (smoke.sh's run() calls it after every step)
down_resume() { [ -n "${DOWN_FLAG:-}" ] && rm -f "$DOWN_FLAG.pause"; return 0; }
# down_paused <flag file> <downed reply>: the watch holds off for this reading: a pause not yet ended, the player down
# (not bled out) with more than DOWN_PAUSE_MARGIN s left
down_paused() {
	local until left
	[ -s "$1.pause" ] || return 1
	read -r until _ < "$1.pause"
	is_num "$until" && [ "$(_now_s)" -lt "$until" ] || return 1
	[ "$(down_phase "$2")" = down ] || return 1
	left=$(field secondsLeft "$2")
	is_num "$left" && _cmp "$left" ">" "$DOWN_PAUSE_MARGIN"
}
# down_stopped <flag file>: the watch saw the host's player down: the run stops here, rig broken (true); false when not
down_stopped() {
	[ -s "$1" ] || return 1
	_rig_stop "the host's player was downed" "Downed says our player is down in the host's game ($(cut -c1-160 "$1")): the step let a player be hurt to 0 health (its set-up must give PLAYER_SHIELD health, shield_on); the host's game was closed before its bleed-out could end in a death and a loaded save"
	return 0
}
# guard_down <step>: before a step, neither player is down (the watch runs only in a whole run); one that is stops the run
guard_down() {
	local w r
	for w in host vm; do
		r=$(dc $w downed)
		down_now "$r" || continue
		[ $w = host ] && down_close_host
		_rig_stop "the $w's player was downed" "before $1: Downed says our player is down in the $w's game ($(cut -c1-160 <<<"$r")): a step let a player be hurt to 0 health"
		return 1
	done
}
alive() { local w; for w in host vm; do if [ "$(dc $w ping)" = pong ]; then echo -n "$w=up "; else echo -n "$w=DOWN "; fi; done; }

# join_way: how the next join goes, url or dev. --join url-first: url (the invite's path) until the run's first session is
# made, then dev for every rejoin (about 17 s, not about 2 min). The first session is marked by a file in the run folder
# (JOIN_MARK, set by smoke.sh), so a step's subshell sees it too.
join_way() { if [ "$JOIN" = url-first ]; then if [ -n "${JOIN_MARK:-}" ] && [ -e "$JOIN_MARK" ]; then echo dev; else echo url; fi; else echo "$JOIN"; fi; }
# vm_join: the VM joins the host's lobby: JOIN=url gives the VM's Steam client the lobby's steam://joinlobby address (the
# path an accepted invite takes), JOIN=dev tells its game the lobby id. The address names the host's Steam id: it is
# passed from one game to the other and never printed or written; the VM's scheduled task that held it is removed.
vm_join() {
	local lobby url task started gone
	lobby=$(field lobby "$(dc host status)")
	[ -n "$lobby" ] && [ "$lobby" != 0 ] || { echo "the host has no lobby"; return 1; }
	if [ "$(join_way)" = dev ]; then
		[ "$(dc vm "steam join $lobby")" = joining ] || { echo "the VM's game refused to join"; return 1; }
		return 0
	fi
	url=$(dc host "steam joinurl")
	[[ $url =~ ^steam://joinlobby/$APP_ID/$lobby/[0-9]+$ ]] || { echo "the host gave no join address"; return 1; }
	dc vm "steam expectjoin" >/dev/null
	# Steam starts the game itself when it is given the address and none runs: one with its achievements on (awards.sh)
	started=$(awards_game vm); [ -n "$started" ] && [ "$started" = "$(_awards_started vm)" ] || { echo "the VM's game does not run any more: no address given to its Steam, which would start one itself"; return 1; }
	task=SkyrimCoop-Join-$(date +%H%M%S)
	started=$(vmssh "& $VM_RUN -Name '$task' -Exe 'C:\Program Files (x86)\Steam\steam.exe' -Arguments '$url'")
	url=""
	gone=$(vmssh "\$n = '$task'; for (\$i = 0; \$i -lt 30 -and (Get-ScheduledTask -TaskName \$n -ErrorAction SilentlyContinue).State -eq 'Running'; \$i++) { Start-Sleep 1 }; if ((Get-ScheduledTask -TaskName \$n -ErrorAction SilentlyContinue).State -ne 'Running') { Unregister-ScheduledTask -TaskName \$n -Confirm:\$false -ErrorAction SilentlyContinue }; if (Get-ScheduledTask -TaskName \$n -ErrorAction SilentlyContinue) { 'kept' } else { 'gone' }")
	[ "$gone" = gone ] || echo "WARN: the VM's scheduled task $task is still there (it names the host's Steam id); smoke.sh removes it at the end"
	grep -q started <<<"$started" || { echo "could not start the VM's Steam with the join address"; return 1; }
	return 0
}
# session_up: the host hosts and the VM joins; 0 when both say so within 90 s. Prints why not.
session_up() {
	local r
	r=$(dc host 'session host'); [[ $r == hosting* ]] || { echo "the host's game would not host: $r"; return 1; }
	wait_until 60 lobby_open || { echo "no Steam lobby in 60 s"; return 1; }
	r=$(vm_join) || { echo "$r"; return 1; }
	[ -n "$r" ] && echo "$r"
	wait_until 90 joined_both || { echo "not both in the session after 90 s: host $(dc host 'session status' | cut -c1-120); vm $(dc vm 'session status' | cut -c1-120)"; return 1; }
}
lobby_open() { local l; l=$(field lobby "$(dc host status)"); [ -n "$l" ] && [ "$l" != 0 ]; }

# move_stats <csv>: what a leg's samples show, one line of key=value. The CSV's columns: i, the mover's x y z and speed,
# the watcher's stand-in x y z and graph Speed, the mover's graphSprint (1 sprinting) and the stand-in's shown= (r when
# it shows a sprint) and its stride= (how far its foot swung under it in the last 0.8 s, u). "moving" samples are those whose mover speed is above 10. sprinting: samples where the mover
# sprints; sprintshown: the % of those where the stand-in shows it; falsesprint: the % of the others where it shows one.
move_stats() {
	awk -F, 'NR > 1 && $2 != "" && $6 != "" {
			n++; e = sqrt(($2-$6)^2 + ($3-$7)^2); s += e; if (e > mx) mx = e
			if (n == 1) { x0 = $2; y0 = $3; sx0 = $6; sy0 = $7 }
			x1 = $2; y1 = $3; sx1 = $6; sy1 = $7
			if ($5 > 10) { mv++; if ($9 != "none" && $9 > 0 && (NF < 12 || $12 + 0 > 15)) legs++; if ($12 == "unseen") un++ }
			if ($10 == "1") { sp++; if ($11 ~ /r/) spshown++ } else { nsp++; if ($11 ~ /r/) falsesp++ }
		}
		END {
			moved = sqrt((x1-x0)^2 + (y1-y0)^2); smoved = sqrt((sx1-sx0)^2 + (sy1-sy0)^2)
			printf "n=%d moved=%.0f smoved=%.0f follow=%.0f mean=%.0f max=%.0f moving=%d legs=%.0f sprinting=%d sprintshown=%.0f falsesprint=%.0f", n, moved, smoved,
				(moved > 0 ? 100 * smoved / moved : 0), (n ? s / n : -1), mx, mv, (mv > un ? 100 * legs / (mv - un) : 0),
				sp, (sp ? 100 * spshown / sp : 0), (nsp ? 100 * falsesp / nsp : 0)
			printf un ? " unseen=%d\n" : "\n", un
		}' "$1"
}
# shown_has <letter> <standins reply>: the stand-in shows that gait (shown= m moving, s sneaking, r sprinting, j in the air, w swimming)
# sprint_word <standins reply>: what a stand-in shows, its flags read first: sprint, or none; nothing when they were not
# read (no reply, no stand-in in it), so a silent game is never "no sprint"
sprint_word() {
	local s; s=$(field shown "$1")
	[[ $s =~ ^[-m][-s][-r][-jw]+$ ]] || return 0
	if [[ $s == ??r* ]]; then echo sprint; else echo none; fi
}
# rest_no_sprint <label> <watcher>: its stand-in, its friend standing still, shows no sprint
rest_no_sprint() { expect_eq "$1: at rest, the stand-in shows no sprint" "$(sprint_word "$(dc "$2" standins)")" none; }
shown_has() { [[ $(field shown "$2") == *"$1"* ]]; }

# --- the steps -------------------------------------------------------------------------------------------------
step_preflight() {
	section "preflight: both games, the build, the host's saves"
	local w s hs vs a b
	no_fallout || { _rig_stop "Fallout 4 runs" "Fallout 4 runs on the rig: one game at a time"; return; }
	for w in host vm; do
		s=$(dc $w status)
		if [ -z "$s" ]; then
			if [ $w = vm ] && [ "$(vmssh 'echo up' | tr -d '[:space:]')" != up ]; then rig_broken ssh "$w: the dev channel answers" "ssh to the VM does not answer"
			else rig_broken game "$w: the dev channel answers" "no status: the game is not running, or its dev channel is off (bDevChannel)"; fi
			continue
		fi
		pass "$w: the dev channel answers" "protocol $(field protocol "$s")"
		# the version of the SkyrimSE.exe in that machine's game folder (1.7.104.0, or 1.5.97.0 for a 1.5.97 copy)
		if [ $w = host ]; then want=$(powershell -NoProfile -Command "(Get-Item -LiteralPath '$(cygpath -w "$HOST_GAME")\\SkyrimSE.exe').VersionInfo.FileVersion" | tr -d '\r')
		else want=$(vmssh "(Get-Item -LiteralPath '${VM_GAME//\//\\}\\SkyrimSE.exe').VersionInfo.FileVersion"); fi
		expect_eq "$w: game version" "$(field game "$s")" "${want:-1.7.104.0}"
		expect_eq "$w: the Address Library resolved" "$(field addrlib "$s")" ok
		runtime_judge "$w" "$(field game "$s")" "$(field runtime "$s")" "$(field seoff "$s")"
		expect_ge "$w: the tick runs" "$(field ticks "$s")" 1
		expect_eq "$w: Steam usable" "$(field steam "$s")" ready
		expect_eq "$w: Steam app" "$(field app "$s")" "$APP_ID"
		[ $w = host ] && hs=$s || vs=$s
	done
	[ -f "$STALL_DUMP" ] || warn "a VM game that stops for good can be dumped" "no $STALL_DUMP on this machine: the run says it stopped, with no dump"
	[ -n "${hs:-}" ] && [ -n "${vs:-}" ] && expect_eq "both games speak the same protocol" "$(field protocol "$vs")" "$(field protocol "$hs")"
	for w in host vm; do sound_check "$w"; done
	# the frame rate: told here; the guard before each step that times something stops that step when it is low
	s=$(tick_rates)
	for w in host vm; do
		a=$(field $w "$s")
		if is_num "$a" && [ "$a" -ge "$MIN_TICK_RATE" ]; then pass "$w: its frame rate" "$a ticks/s (at least $MIN_TICK_RATE)"
		else warn "$w: its frame rate" "'$a' ticks/s, under $MIN_TICK_RATE: the steps that time something will not run while it stays so"; fi
	done
	a=$(dll_md5 host); b=$(dll_md5 vm)
	if [ -n "$a" ] && [ "$a" = "$b" ]; then pass "the same SkyrimCoop.dll on both" "md5 $a"; else fail "the same SkyrimCoop.dll on both" "host '${a:-none}', vm '${b:-none}'"; fi
	if [ -n "${CHECK_DLL:-}" ]; then expect_eq "the DLL is the build asked for (CHECK_DLL)" "$a" "$CHECK_DLL"; fi
	no_host_load ""
	card_ready || return
	for w in host vm; do archives_ready "$w" || return; done
	for w in host vm; do encounters_watch "$w" || return; done
}
# sound_line <who>: what the plugin's log says of its game's sound as it started: on, off or unknown; empty: not said
sound_line() { mkdir -p "$A_OUT"; _log_fetch "$1" "$A_OUT/logsound-$1"; sed -n "s/.*Config: the game's sound is \([a-z]*\) .*/\1/p" "$A_OUT/logsound-$1/0.log" 2>/dev/null | tail -1; }
# sound_check <who>: a player's game has sound, and a line of talk may never end in one without: off is the rig's, by name
# (a WARN when VM_NO_AUDIO=1 asked for it)
sound_check() {
	local s; s=$(sound_line "$1")
	if [ "$s" = on ]; then pass "$1: its game's sound is on" "its log says so"
	elif [ "$1" = vm ] && [ "$s" = off ] && [ "$VM_NO_AUDIO" = 1 ]; then warn "vm: its game's sound is on" "off, as VM_NO_AUDIO=1 asked: nothing that needs sound is tested in the VM this round"
	else rig_fault state "$1: its game's sound is on" "its log says: ${s:-nothing}; players have sound (start.ps1's output says what it did to the setting)"; fi
}
# runtime_judge <who> <game version> <runtime=> <seoff=>: the plugin runs on the line of its game (docs/DESIGN.md, "Both game
# lines"): SE on 1.5.97, AE on 1.6 and later. On AE no feature is off; on SE the ones turned off there (src/RuntimeFeatures.h)
# are told, a warning, not a failure: the run goes on without them.
runtime_judge() {
	local want=AE
	[ "$2" = 1.5.97.0 ] && want=SE
	expect_eq "$1: the plugin runs on its game's line ($2)" "$3" "$want"
	if [ "$want" = AE ]; then expect_eq "$1: no feature is off on this line" "$4" 0
	elif [ "$4" = 0 ]; then pass "$1: no feature is off on the Special Edition" "seoff=0"
	else warn "$1: features off on the Special Edition" "seoff=$4: the plugin's log lists them at startup"; fi
}
# no_host_load <label prefix>: the host's game has loaded no save since it started (turn 1 of 2026-11-21 loaded the
# maintainer's own through Continue). One that did is not run on: whatever happens next would happen to that save's
# world. smoke.sh's set-up calls it on every run, whatever steps are picked; preflight lists it again.
no_host_load() {
	if [ ! -s "$HOST_SKSE/SkyrimCoop.log" ]; then
		_rig_stop "the host's plugin log is not there" "no $HOST_SKSE/SkyrimCoop.log: whether the host's game loaded a save can't be told"
		return 1
	fi
	if grep -aq 'Load: about to load' "$HOST_SKSE/SkyrimCoop.log"; then
		_rig_stop "the host's game loaded a save" "its log says 'Load: about to load' since it started: reach the world with start.sh --cell (coc), never Continue or Load"
		return 1
	fi
	pass "${1}the host's game loaded no save since it started" "its log has no 'Load: about to load'"
}
# dll_md5 host|vm: the md5 of the SkyrimCoop.dll the game loads
dll_md5() {
	if [ "$1" = host ]; then md5sum "$HOST_GAME/Data/SKSE/Plugins/SkyrimCoop.dll" 2>/dev/null | cut -d' ' -f1
	else vmssh "(Get-FileHash -Algorithm MD5 -LiteralPath '$VM_GAME/Data/SKSE/Plugins/SkyrimCoop.dll').Hash" | tr -d '[:space:]' | tr 'A-F' 'a-f'; fi
}

step_world() {
	section "world: both players in the world, near each other"
	local w a b d
	for w in host vm; do
		if in_world $w; then pass "$w: in the world with no box open" "$(dc $w where | cut -c1-90)"; continue; fi
		close_boxes $w "$w: in the world with no box open" && continue
		place $w "$w: in the world with no box open"
	done
	for w in host vm; do encounters_off $w "the steps"; done
	a=$(pos_of host); b=$(pos_of vm); d=$(dist2 "$a" "$b")
	if same_space && [ -n "$d" ] && [ "$d" -le "$NEAR" ]; then
		pass "the two players are near each other" "$d u apart in one $(space_in "$(dc host where)" | cut -d' ' -f1)"
	else
		place host "the two players are near each other" && place vm "the two players are near each other"
		a=$(pos_of host); b=$(pos_of vm); d=$(dist2 "$a" "$b")
		if same_space; then expect_le "the two players are near each other, after coc" "$d" "$NEAR" u
		else fail "the two players are near each other, after coc" "not in one space: host $(space_in "$(dc host where)"), vm $(space_in "$(dc vm where)")"; fi
	fi
	mirror_inline mirror_apart   # the two rig characters given faces of their own before the session (steps/mirror.sh)
}
# same_space: both players in one worldspace outside, or in one cell inside
same_space() { local a; a=$(space_in "$(dc host where)"); [ -n "$a" ] && [ "$a" = "$(space_in "$(dc vm where)")" ]; }
# place <who> <check>: coc $SMOKE_CELL (from the main menu, or to bring the players together), then up to 90 s for that
# player in the world with no box open. A HEAL when it works (console placement, said); not healed otherwise.
place() {
	encounters_inn "$1"
	if coc_to "$1" "$SMOKE_CELL"; then healed "$2" "$1: put in $SMOKE_CELL with coc (console placement): $(dc "$1" where | cut -c1-80)"; return 0; fi
	close_boxes "$1" "$2" && _there "$1" "$SMOKE_CELL" && { healed "$2" "$1: put in $SMOKE_CELL with coc (console placement): $(dc "$1" where | cut -c1-80)"; return 0; }
	rig_unhealed state "$2" "$ARRIVE_WHY"
	return 1
}
# close_boxes <who> <check>: the player is in the world but a box holds its input (`where`: modal=1), e.g. the tutorial
# the game opens at a first conjuration cast. A tutorial box is closed the way the game closes it (dev `boxes close`: a
# hide message, as its own button sends, src/game/HelpBoxes.h), a HEAL said in the run; 0 when the player is then in the
# world with no box open within 10 s. Any other box (a message box, a book, the lock) is not closed; 1, its name said.
# The plugin keeps the game's tutorials off on the rig (bShowTutorials, in memory), so this is the fallback.
close_boxes() {
	local r
	[[ $(dc "$1" where) == cell=* ]] || return 1
	r=$(dc "$1" 'boxes close')
	if [[ $r != closed=* ]] || [ "$(field closed "$r")" = none ]; then echo "     $1: no box closed (boxes close: ${r:-no reply})"; return 1; fi
	if wait_until 10 in_world "$1"; then healed "$2" "$1: the game's $(field closed "$r") box closed (dev boxes close, as its own button does)"; return 0; fi
	echo "     $1: boxes close ($r) left a box open: $(dc "$1" where | grep -o 'menus=.*')"
	return 1
}

step_join() {
	local r ms way; way=$(join_way)   # read before the join: a url-first run's first join marks the session made
	section "join: the host hosts, the VM joins over Steam ($way)"
	dc vm 'session leave' >/dev/null; dc host 'session leave' >/dev/null; dc host 'steam stophost' >/dev/null; sleep 3
	if r=$(session_up); then
		pass "the VM joins the host's session ($([ "$way" = url ] && echo "steam://joinlobby, an invite's path" || echo "by lobby id"))" "vm: $(dc vm 'session status' | cut -c1-80)"
	else
		fail "the VM joins the host's session" "$r"; return
	fi
	[[ $r == WARN:* ]] && warn "the VM's join task is removed" "${r#WARN: }"
	expect_eq "host: its role" "$(field role "$(dc host 'session status')")" host
	expect_eq "vm: its role" "$(field role "$(dc vm 'session status')")" friend
	ms=$(log_since_mark vm 'Session: in the session as player' | tail -1 | sed -n 's/.*, \([0-9]*\) ms after asking.*/\1/p')
	warn_gt "the join's time (asked to in the session)" "${ms:-}" "$LIMIT_JOIN_MS" ms
	expect_log_none vm "vm: the host turned it away" 'Session: the host turned us away'
}

step_see() {
	section "see: each game's stand-in of the other"
	local w o s a b
	for w in host vm; do still $w; done
	for w in host vm; do
		o=$(other $w)
		if wait_until 30 placed $w; then pass "$w: a stand-in of the $o's player is placed" "$(dc $w standins | grep -o 'standin=[0-9A-F]*' | head -1)"
		else fail "$w: a stand-in of the $o's player is placed" "$(dc $w standins | cut -c1-200)"; continue; fi
		s=$(dc $w standins)
		expect_eq "$w: the stand-in is dressed as its friend" "$(field dressed "$s")" 1
		expect_eq "$w: the stand-in shows its friend's name" "$(field named "$s")" friend
		# Nothing to talk to: the game offers it no talk (no "Talk" prompt, talk=0) and its activation is blocked (blocked=1)
		expect_eq "$w: the game offers no talk with the stand-in (no Talk prompt)" "$(field talk "$s")" 0
		expect_eq "$w: the stand-in's activation is blocked" "$(field blocked "$s")" 1
		# Nothing said of itself: the engine makes it no line (no Hello, chatter or bark: silent=1)
		expect_eq "$w: the stand-in never speaks of itself (no Hello or chatter)" "$(field silent "$s")" 1
	done
	sleep 2
	for w in host vm; do
		o=$(other $w)
		a=$(standin_at $w); b=$(pos_of $o)
		expect_le "$w: the stand-in stands where the $o's player stands" "$(dist2 "$a" "$b")" "$LIMIT_REST" u
		facing "$w: the stand-in faces the way the $o's player faces" "$w"
		expect_no_strays "$w: no stray stand-ins" $w
		a=$(field received "$(dc $w 'session status')"); sleep 3; b=$(field received "$(dc $w 'session status')")
		is_num "$a" && is_num "$b" && expect_ge "$w: its friend's states keep coming (3 s)" "$((b - a))" 20 states || fail "$w: its friend's states keep coming (3 s)" "received '$a' then '$b'"
	done
}

# step_move <mover>: the mover's legs ($MOVE_LEGS_<MOVER>), the other game watching its stand-in
step_move() {
	local mover=$1 watcher legs leg i=0
	watcher=$(other "$mover")
	section "move: the $mover's player moves, the $watcher watches"
	[ "$mover" = vm ] && legs=$MOVE_LEGS_VM || legs=$MOVE_LEGS_HOST
	to_course "$watcher" "$legs"
	watch "$watcher"
	for leg in $legs; do i=$((i + 1)); move_leg "$mover" "$watcher" "$leg" "$mover leg $i"; done
	unwatch "$watcher"
}
# to_course <watcher> <legs>: the watcher walks to the first leg's end when it stands farther than COURSE_NEAR from it.
# The legs' ends are fixed places (@x,y), so a step run after one that left the players elsewhere had the watcher stand
# far off the course: rerun000848's engine step began 3000 u east of it (after jobs), and the host's stand-in of the VM
# was no longer stepped by the engine, nor swung its feet, from some 1100 u off the host on (most likely out of the
# host's high process list). The engine's movement step runs for the high list's actors only: ProcessLists +77C950
# (AE ID 41306) runs +789320 (AE ID 41444) for each of them, which runs +67BAC0 (AE ID 37350), which calls the movement
# step +67C380 (AE ID 37356). Only the watcher walks (the game's own walk, as a player would); the mover starts where it
# stands, as before.
COURSE_NEAR=${COURSE_NEAR:-800}
to_course() {
	local w=$1 first p tx ty d r
	first=${2%% *}
	[[ $first == @* ]] || return 0
	IFS=, read -r tx ty _ <<<"${first#@}"
	p=$(pos_of "$w"); [ -n "$p" ] || return 0
	d=$(dist2 "$p" "$tx $ty 0")
	is_num "$d" && [ "$d" -gt "$COURSE_NEAR" ] || return 0
	r=$(dc "$w" "walkto $tx $ty 1.0 90 60")
	[[ $r == walking* ]] || { echo "     $w does not walk to the course ($d u off): $r"; return 0; }
	walk_wait "$w" 60
	echo "     $w walked to the course: it stood $d u off, now $(dist2 "$(pos_of "$w")" "$tx $ty 0") u ($WALK_END)"
}
# watch <who>: that player's camera follows its stand-in of the friend (`lookat`, the pad's right stick) until unwatch: the
# game gives a body out of view no pose (+6B6300), so a stand-in nobody looks at has no legs to judge (stride=unseen)
watch() {
	local id r; id=$(dc "$1" standins | grep -oE 'standin=[0-9A-F]{8}' | head -1 | cut -d= -f2)
	r=$(dc "$1" "lookat ${id:-none}")
	[[ $r == looking* ]] || { echo "     $1 does not look at its stand-in: $r"; return 0; }
	sleep 3; echo "     $1 looks at its stand-in: $(dc "$1" lookat)"
}
unwatch() { dc "$1" 'lookat stop' >/dev/null; dc "$1" 'pad off' >/dev/null; }
step_move_vm() { step_move vm; }
step_move_host() { step_move host; }
# leg_target <leg's x> <its y> <the player's "x y z">: the place "x y" the leg ends at
leg_target() {
	if [[ $1 == @* ]]; then echo "${1#@} $2"
	else awk -v p="$3" -v dx="$1" -v dy="$2" 'BEGIN{split(p, a, " "); printf "%.0f %.0f\n", a[1]+dx, a[2]+dy}'; fi
}
# sprint_press <mover> <its where reply>: taps lb when the mover runs but does not sprint. The game's sprint is a toggle: one
# press turns it (SprintHandler, SE 1.7.104 +7B3B40), and the game turns it off again while the stick is not forward or
# points to the side (+761490). So a press at a standing start, or in the turn onto the leg, is lost, and holding the button
# does nothing more. The turn onto the leg is read from dir= (the way the player moves from the way they face, 256 to a
# turn): seen on the rig, presses at 65 and 31 did nothing and ones at 246 and 0 sprinted. What +761490 asks each frame:
# the toggle on, the player running, on no mount, not over its carry weight (+685FC0), in no attack, stamina above 0, the
# stick's forward part above 0 and its side part under fSprintStopThreshold:Controls (0.5): a run more than 30 degrees
# off the way the player faces (dir 21 from 0 or 256) has its sprint ended the next frame. So SPRINT_DIR is 20. (A walk
# once read 234 to 245 the whole way along the road: walkto's turn was inside the game's thumb dead zone, PadPlan::TurnPush.)
# Not sooner than 0.7 s after the last one: a second press before the graph shows the first turns it off.
# Call it in this shell, not in $(): it keeps the time. The pad's reply is in SPRINT_REPLY, empty when nothing was pressed;
# SPRINT_PRESSES counts the presses (move_leg zeroes it for each sprint leg).
SPRINT_PRESSED=0; SPRINT_PRESSES=0; SPRINT_REPLY=""; SPRINT_DIR=${SPRINT_DIR:-20}
# fv <var> <key> <reply> and xyzv <var> <prefix> <reply>: field and xyz into a variable, in this shell. In a move leg's
# sample loop each $(field) is a fork of ~60 ms in Git Bash: twelve of them made a row ~1.2 s, so a sprint leg of ~1250 u
# had 3 rows and a run of ~950 u had 3 (full-19, 2026-12-19: the sprint legs' "too few sprinting samples" and leg 2's
# foot swing judged on 3 rows). The pair of dc calls is all a row costs now.
fv() { local re="(^| )$2=([^ ]*)"; if [[ $3 =~ $re ]]; then printf -v "$1" '%s' "${BASH_REMATCH[2]}"; else printf -v "$1" '%s' ""; fi; }
xyzv() { local re="$2\\(([-0-9.]*),([-0-9.]*),([-0-9.]*)\\)"; if [[ $3 =~ $re ]]; then printf -v "$1" '%s %s %s' "${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}" "${BASH_REMATCH[3]}"; else printf -v "$1" '%s' ""; fi; }
sprint_press() {
	SPRINT_REPLY=""
	local now=${EPOCHREALTIME/[.,]/}; now=$((now / 1000))
	local gs sa spd dir; fv gs graphSprint "$2"; fv sa sprintAsked "$2"; fv spd speed "$2"; fv dir dir "$2"
	[ "$gs" = 1 ] && return 0
	[ "$sa" = 1 ] && return 0   # the toggle is on already: a press now would turn it off again
	spd=${spd%%.*}; [[ $spd =~ ^-?[0-9]+$ ]] && [ "$spd" -gt 100 ] || return 0
	[[ $dir =~ ^[0-9]+$ ]] && [ "$dir" -gt "$SPRINT_DIR" ] && [ "$dir" -lt $((256 - SPRINT_DIR)) ] && return 0
	[ $((now - SPRINT_PRESSED)) -ge 700 ] || return 0
	SPRINT_PRESSED=$now; SPRINT_PRESSES=$((SPRINT_PRESSES + 1))
	SPRINT_REPLY=$(dc "$1" 'pad button lb 150'); SPRINT_REPLY=${SPRINT_REPLY:-no reply}
}
# move_leg <mover> <watcher> "x,y,speed[,sprint]" <label>
move_leg() {
	local mover=$1 watcher=$2 label=$4 dx dy speed how p0 tx ty r f k mp sp m s st want st0 stats a b radius=60
	MOVE_LEG_SKIPPED=0
	IFS=, read -r dx dy speed how <<<"$3"
	[ "$how" = sprint ] && { label="$label (sprint)"; radius=80; }   # a sprint turns wide: a wider arrival, no circling
	p0=$(pos_of "$mover"); [ -n "$p0" ] || { rig_broken game "$label: the walk" "$mover's player has no place ($(dc "$mover" where | cut -c1-80))"; return; }
	read -r tx ty < <(leg_target "$dx" "$dy" "$p0")
	want=$(dist2 "$p0" "$tx $ty 0")
	# a leg that starts near its end has nothing to judge: full-19 (2026-12-19) began host leg 1 132 u from its end, the
	# player stopped 95 u short (radius 60) and the run's two rig faults stopped the round. Such a leg is passed over.
	if is_num "$want" && [ "$want" -lt "${MIN_LEG_U:-300}" ]; then
		echo "     $label: passed over: it starts $want u from its end (under ${MIN_LEG_U:-300} u), nothing to judge"; MOVE_LEG_SKIPPED=1; return
	fi
	if [ "$how" = sprint ]; then dc "$mover" "lookat $tx $ty" >/dev/null; sleep 3; dc "$mover" 'lookat stop' >/dev/null; fi   # faces the way first: no turn in it
	r=$(dc "$mover" "walkto $tx $ty $speed $radius 60")
	[[ $r == walking* ]] || { rig_broken input "$label: the walk" "$mover's walkto refused: $r"; return; }
	f=$A_OUT/samples-${label//[ ()]/-}.csv; echo "i,mx,my,mz,mspeed,sx,sy,sz,sgraph,msprint,sshown,sstride,masked,mdir,mstamina" > "$f"
	# a sprint leg is short in time: no pause between its samples, and the walk's end is asked for at every third only
	local pause=0.2 most=90 ask=1; [ "$how" = sprint ] && { pause=0; most=180; ask=3; SPRINT_PRESSES=0; }
	for ((k = 1; k <= most; k++)); do
		mp=$(dc "$mover" where); sp=$(dc "$watcher" standins)
		if [ "$how" = sprint ]; then
			sprint_press "$mover" "$mp"; r=$SPRINT_REPLY
			[[ -z $r || $r == button* ]] || { still "$mover"; rig_broken input "$label: the sprint" "$mover's pad refused lb: $r"; return; }
		fi
		xyzv m 'pos=' "$mp"; xyzv s ' at=' "$sp"; m=${m:-"  "}; s=${s:-"  "}   # a missing place keeps its three columns
		local c1 c2 c3 c4 c5 c6 c7 c8 c9
		fv c1 speed "$mp"; fv c2 graphSpeed "$sp"; fv c3 graphSprint "$mp"; fv c4 shown "$sp"; fv c5 stride "$sp"
		fv c6 sprintAsked "$mp"; fv c7 dir "$mp"; fv c8 stamina "$mp"
		echo "$k,${m// /,},$c1,${s// /,},$c2,$c3,$c4,$c5,$c6,$c7,$c8" >> "$f"
		[ $((k % ask)) = 0 ] && { st=$(dc "$mover" walkto); [[ $st == "not walking"* ]] && break; }
		[ "$pause" = 0 ] || sleep "$pause"
	done
	still "$mover"; sleep 2
	st0=$(dc "$mover" walkto)
	stats=$(move_stats "$f"); echo "     $label: $stats (samples in $f)"
	if [ "$how" = sprint ]; then   # what both games say of the sprint once it is over, for a stand-in that goes on with it
		echo "     $label, after: $mover: $(dc "$mover" where | cut -c1-320)"
		echo "     $label, after: $watcher: $(dc "$watcher" standins | cut -c1-600)"
	fi
	# the walk is the rig's input: one that never got going is a rig fault, and the step runs once more
	r=$(dist2 "$p0" "$(pos_of "$mover")")
	if ! is_num "$r" || [ "$r" -lt $((want / 2)) ]; then
		rig_fault walk "$label: the walk" "$mover moved '$r' of $want u ($st0)"; return
	fi
	pass "$label: the walk" "$mover moved $r of $want u at speed $speed ($(cut -c1-60 <<<"$st0"))"
	[ "$(field n "$stats")" -gt 0 ] 2>/dev/null || { fail "$label: the $watcher's stand-in is seen while its friend moves" "no sample had both places: $(dc "$watcher" standins | cut -c1-160)"; return; }
	# a leg too short to sample (a run again that starts near the leg's end) is judged not at all: its share of the way
	# covered is a ratio of two or three samples, the stand-in's ~100 ms behind (0 % on the rig)
	if [ "$(field moving "$stats")" -lt 2 ] 2>/dev/null; then
		rig_fault walk "$label: the stand-in's legs" "fewer than 2 samples of $mover moving: the leg is too short to judge"; return
	fi
	expect_ge "$label: the stand-in covers its friend's way" "$(field follow "$stats")" "$LIMIT_FOLLOW" %
	expect_le "$label: mean distance stand-in to friend while moving" "$(field mean "$stats")" "$LIMIT_MEAN" u
	warn_gt "$label: mean distance stand-in to friend while moving (soft)" "$(field mean "$stats")" "$SOFT_MEAN" u
	expect_le "$label: largest distance stand-in to friend while moving" "$(field max "$stats")" "$LIMIT_MAX" u
	legs_seen "$label: the stand-in's legs move (its foot swings while its friend moves)" "$stats"
	if [ "$how" = sprint ]; then sprint_judge "$label" "$mover" "$stats" "$SPRINT_PRESSES"
	else
		expect_le "$label: the stand-in shows no sprint while its friend does not" "$(field falsesprint "$stats")" "$LIMIT_FALSE_SPRINT" %
	fi
	a=$(standin_at "$watcher"); b=$(pos_of "$mover")
	expect_le "$label: at rest, the stand-in where its friend stopped" "$(dist2 "$a" "$b")" "$LIMIT_REST" u
	facing "$label: at rest, the stand-in faces the way its friend faces" "$watcher"
	r=$(field graphSpeed "$(dc "$watcher" standins)")
	expect_le "$label: at rest, the stand-in's legs stop (graph Speed)" "$r" 5
	rest_no_sprint "$label" "$watcher"
}

# legs_seen <check> <stats line>: a stand-in's legs, judged on the samples in which the watcher saw it (move_stats and
# gait_stats leave the others out); fewer than 2 of those is the rig's fault, not the mod's
legs_seen() {
	local un; un=$(field unseen "$2"); un=${un:-0}
	if [ $(($(field moving "$2") - un)) -lt 2 ]; then rig_fault input "$1" "the watcher did not have it in view ($un samples of it unseen): no legs to judge"; return; fi
	expect_ge "$1" "$(field legs "$2")" "$LIMIT_LEGS" %
}

# sprint_judge <label> <mover> <move_stats line> [presses]: a sprint leg's check. The press is the rig's input: a mover that never
# sprinted is a rig fault, as a walk that never got going, and so are too few sprinting samples to judge a share (one or
# two samples that fall in the ~100 ms before the stand-in shows it would be a coin toss, not the mod's failure).
sprint_judge() {
	local n; n=$(field sprinting "$3")
	if { ! is_num "$n" || [ "$n" = 0 ]; } && [ "${4:-}" = 0 ]; then rig_fault input "$1: the sprint" "lb never pressed: the $2 never ran within $SPRINT_DIR of the way it faced (dir)"
	elif ! is_num "$n" || [ "$n" = 0 ]; then rig_fault input "$1: the sprint" "lb pressed${4:+ $4 time(s)} while it ran, but the $2's graphSprint never read 1"
	elif [ "$n" -lt "$MIN_SPRINT_SAMPLES" ]; then rig_fault input "$1: the sprint" "too few sprinting samples ($n, fewer than $MIN_SPRINT_SAMPLES) to judge"
	else expect_ge "$1: the stand-in sprints while its friend sprints (shown r)" "$(field sprintshown "$3")" "$LIMIT_SPRINT" "% of $n samples"; fi
}

step_gait() {
	local mover watcher
	for mover in vm host; do
		watcher=$(other $mover)
		section "gait: the $mover's player sneaks and jumps, the $watcher watches"
		gait_sneak "$mover" "$watcher"
		gait_jump "$mover" "$watcher"
	done
}
gait_sneak() {
	local mover=$1 watcher=$2 k seen=""
	still "$mover"
	dc "$mover" 'pad button ls 150' >/dev/null; sleep 1.5
	if [ "$(field graphSneak "$(dc "$mover" where)")" != 1 ]; then rig_fault input "$mover sneaks: the press" "the left stick press left the $mover's player standing ($(dc "$mover" where | grep -o 'graphSneak=[^ ]*'))"; return; fi
	for ((k = 0; k < 15; k++)); do shown_has s "$(dc "$watcher" standins)" && { seen=1; break; }; sleep 0.2; done
	[ -n "$seen" ] && pass "$mover sneaks: the $watcher's stand-in sneaks" "shown=$(field shown "$(dc "$watcher" standins)")" || fail "$mover sneaks: the $watcher's stand-in sneaks" "shown=$(field shown "$(dc "$watcher" standins)") for 3 s"
	dc "$mover" 'pad button ls 150' >/dev/null; sleep 1.5; seen=""
	# the press to stand up must have reached the mover's game, or a stand-in still sneaking is right, not the mod's FAIL
	if [ "$(field graphSneak "$(dc "$mover" where)")" = 1 ]; then rig_fault input "$mover stands up: the press" "the left stick press left the $mover's player sneaking"; still "$mover"; dc "$mover" 'pad button ls 150' >/dev/null; sleep 1; return; fi
	for ((k = 0; k < 15; k++)); do shown_has s "$(dc "$watcher" standins)" || { seen=1; break; }; sleep 0.2; done
	[ -n "$seen" ] && pass "$mover stands up: the $watcher's stand-in stands up" "shown=$(field shown "$(dc "$watcher" standins)")" || fail "$mover stands up: the $watcher's stand-in stands up" "still sneaking 3 s after"
}
gait_jump() {
	local mover=$1 watcher=$2 k z0 z top="" seen=""
	still "$mover"; sleep 1
	z0=$(pos_of "$mover" | cut -d' ' -f3)
	dc "$mover" 'pad button y 100' >/dev/null
	for ((k = 0; k < 12; k++)); do
		shown_has j "$(dc "$watcher" standins)" && seen=1
		z=$(pos_of "$mover" | cut -d' ' -f3); is_num "$z" && is_num "$z0" && _cmp "$z" '>' "$((${z0%.*} + 20))" && top=1
		sleep 0.15
	done
	if [ -z "$top" ]; then rig_fault input "$mover jumps: the press" "the Y press did not lift the $mover's player 20 u"; return; fi
	[ -n "$seen" ] && pass "$mover jumps: the $watcher's stand-in shows the jump" "seen in the air" || fail "$mover jumps: the $watcher's stand-in shows the jump" "no j in its shown= while the $mover's player was in the air"
}

step_save_rejoin() {
	section "save: the VM saves mid-session (the host never saves)"
	local r s saves n0 id0 hid0
	# the run's mark stays where it is (final's log checks read from it): the save's line is counted before and after
	saves=$(log_since_mark vm "Save: saving \"$SAVE_NAME" | wc -l)
	n0=$(placements vm)
	id0=$(field standin "$(dc vm standins)"); hid0=$(field standin "$(dc host standins)")
	r=$(dc vm "console save $SAVE_NAME"); [ "$r" = ran ] || { fail "vm: saves mid-session" "the console refused: $r"; return; }
	sleep 8
	if [ "$(dc vm ping)" != pong ]; then fail "vm: the game lives through its save" "its dev channel went silent after the save (a crash? see the crash scan)"; _rig_stop "the VM's game went down" "after its save mid-session"; return; fi
	pass "vm: the game lives through its save" "its dev channel answers"
	expect_ge "vm: its log says it saved" "$(log_since_mark vm "Save: saving \"$SAVE_NAME" | wc -l)" $((saves + 1))
	expect_no_strays "vm: no stray stand-ins after its save" vm
	wait_until 15 placed vm && pass "vm: its stand-in of the host is back after the save" "$(dc vm standins | grep -o 'standin=[0-9A-F]* placed=[0-9]*' | head -1)" || fail "vm: its stand-in of the host is back after the save" "$(dc vm standins | cut -c1-160)"
	save_kept_check vm "$id0" "$n0"
	placed host && pass "host: its stand-in of the VM stays through the VM's save" "$(dc host standins | grep -o 'standin=[0-9A-F]*' | head -1)" || fail "host: its stand-in of the VM stays through the VM's save" "$(dc host standins | cut -c1-160)"
	expect_eq "host: its stand-in of the VM is the same one after the VM's save" "$(field standin "$(dc host standins)")" "$hid0"
	expect_eq "vm: exactly one stand-in after its save (live actors of a stand-in base, presetActors less held=)" "$(standins_live vm)" 1
	expect_eq "host: exactly one stand-in after the VM's save (live actors of a stand-in base, presetActors less held=)" "$(standins_live host)" 1

	section "leave: the VM leaves, then joins again"
	r=$(dc vm 'session leave'); [[ $r == left* ]] || fail "vm: leaves" "$r"
	gone_from host && pass "host: the VM's stand-in goes when it leaves" "$(dc host standins | cut -c1-80)" || fail "host: the VM's stand-in goes when it leaves" "$(dc host standins | cut -c1-200)"
	expect_no_strays "host: no stray stand-ins after the VM left" host
	expect_no_strays "vm: no stray stand-ins after it left" vm
	if r=$(vm_join) && wait_until 90 joined_both; then pass "vm: joins again" "$(dc vm 'session status' | cut -c1-80)"; else fail "vm: joins again" "$r"; return; fi
	wait_until 30 placed host && wait_until 30 placed vm && pass "both: stand-ins placed again after the rejoin" "" || fail "both: stand-ins placed again after the rejoin" "host $(dc host standins | grep -o 'standin=[0-9A-F]* placed=[0-9]* dressed=[01] at=[^ ]*' | head -1), vm $(dc vm standins | grep -o 'standin=[0-9A-F]* placed=[0-9]* dressed=[01] at=[^ ]*' | head -1)"

	section "load: the VM loads its own save in the session"
	r=$(dc vm "console load $SAVE_NAME"); [ "$r" = ran ] || { fail "vm: loads its save" "the console refused: $r"; return; }
	sleep 5
	if wait_until 90 in_world vm; then pass "vm: back in the world after its load" "$(dc vm where | cut -c1-80)"; else fail "vm: back in the world after its load" "$(dc vm where | cut -c1-160)"; return; fi
	sleep 5
	expect_no_strays "vm: no stray stand-ins after the load (none came back from the save)" vm
	wait_until 30 welcomed vm && pass "vm: still in the session after its load" "" || fail "vm: still in the session after its load" "$(dc vm 'session status' | cut -c1-160)"
	wait_until 30 placed vm && pass "vm: its stand-in of the host is back after the load" "" || fail "vm: its stand-in of the host is back after the load" "$(dc vm standins | cut -c1-160)"

	section "end: the host ends the session, then hosts again"
	r=$(dc host 'session leave'); [[ $r == left* ]] || fail "host: ends the session" "$r"
	gone_from vm && pass "vm: the host's stand-in goes when the host ends the session" "" || fail "vm: the host's stand-in goes when the host ends the session" "$(dc vm standins | cut -c1-200)"
	s=$(dc vm 'session status')
	[ "$(field connection "$s")" != up ] && pass "vm: its connection is down" "$(field connection "$s")" || fail "vm: its connection is down" "$s"
	expect_no_strays "host: no stray stand-ins after ending" host
	expect_no_strays "vm: no stray stand-ins after the host ended" vm
	dc vm 'session leave' >/dev/null; dc host 'steam stophost' >/dev/null; sleep 3
	if r=$(session_up); then pass "both: in one session again" ""; else fail "both: in one session again" "$r"; fi
}
# standins_live <who>: the live actors of a stand-in base in that game's loaded world (`strays`: presetActors counts the
# enabled ones, held= those on their way out left to their detached cell), so a friend standing there twice reads 2.
standins_live() { local r a h; r=$(dc "$1" strays); a=$(field presetActors "$r"); h=$(field held "$r"); is_num "$a" && is_num "${h:-0}" && echo $((a - ${h:-0})) || echo "?($r)"; }
# save_kept_check <who> <stand-in id before> <placements before>: its stand-in stayed in the world through its save (kept out
# of it by the engine's temporary flag, RemotePlayers::BeforeSave): the same id, not placed again, counted kept, and the
# flag off again after it (savingFlags=0)
save_kept_check() {
	local w=$1 id0=$2 n0=$3 r
	r=$(dc "$w" standins)
	expect_eq "$w: its stand-in stayed in the world through its save (the same one)" "$(field standin "$r")" "$id0"
	if is_num "$n0"; then expect_eq "$w: its save did not take the stand-in out and place it again (placements)" "$(field placed "$r")" "$n0"
	else fail "$w: its save did not take the stand-in out and place it again (placements)" "no placed= count before the save: $(cut -c1-160 <<<"$r")"; fi
	expect_ge "$w: the save kept it out of the save while it stayed (keptLastSave=)" "$(field keptLastSave "$r")" 1
	expect_zero "$w: no form of ours still has the temporary flag after the save (savingFlags=)" "$(field savingFlags "$r")"
}
# gone_from <who>: within 30 s, that game has no friend, no stand-in, and every stand-in it sent out is deleted (gone_in;
# the game frees the deleted ones much later, so leaving= itself does not fall to 0 in a run)
gone_from() { wait_until 30 _gone "$1"; }
_gone() { gone_in "$(dc "$1" standins)"; }

# The VM's deaths the run meant: the downed step lets the VM's player bleed out once, after a save of its own
# (deaths_expected_add), and none else. A file in the run's folder, so a step run alone counts too.
deaths_expected() { local n; n=$(cat "$A_OUT/vm-deaths-expected" 2>/dev/null); is_num "$n" && echo "$n" || echo 0; }
deaths_expected_add() { echo $(( $(deaths_expected) + 1 )) > "$A_OUT/vm-deaths-expected"; }
# final_vm_deaths <deaths read in the VM's log>: none, or exactly those a step meant
final_vm_deaths() {
	local want; want=$(deaths_expected)
	if [ "$want" = 0 ]; then expect_zero "vm: its player never died in the run (a death loads its last save)" "$1"
	else expect_eq "vm: its player died only where the downed step let it bleed out ($want, each after a save of its own)" "$1" "$want"; fi
}

# The bug report (src/BugReport.h): the dev `report` writes one now, as the menu's About page does. The file must hold the
# plugin log and none of the game's Windows user or computer names, the rig's private patterns, Steam ids or addresses
# (counts only, as the log's scan).
report_name() { local r=${1#report=}; [[ $1 == report=* ]] || return 0; r=${r##*[\\/]}; [[ $r == SkyrimCoop-report-*.txt ]] && echo "$r"; return 0; }
report_judge() {  # report_judge <file> <label> [name...]: names the scrub takes out (a %...% one is a shell that did not expand it)
	local f=$1 label=$2 n=0 x
	shift 2
	if [ ! -s "$f" ]; then fail "$label bug report: read back" "the file is empty or was not fetched"; return; fi
	if head -1 "$f" | grep -q '^SkyrimCoop .* bug report, ' && grep -q '^It holds:' "$f" && grep -q '^===== SkyrimCoop\.log: ' "$f"; then
		pass "$label bug report: holds the plugin log" "$(wc -c < "$f") bytes"
	else fail "$label bug report: holds the plugin log" "its header or the log's part is missing"; fi
	_privacy_judge "$f" "$label bug report"
	for x in "$@"; do
		case ${x,,} in '' | %* | user | users | admin | administrator | owner | pc | steamuser | default | public | guest | player | windows) continue ;; esac
		n=$((n + $(grep -caiF -- "$x" "$f")))
	done
	expect_zero "$label bug report: the game's Windows user and computer names" "$n"
}
report_check() {  # report_check <who>
	local r name f=$A_OUT/report-$1.txt
	r=$(dc "$1" report); name=$(report_name "$r")
	if [ -z "$name" ]; then fail "$1 bug report: the dev report writes one" "$(cut -c1-120 <<<"$r")"; return; fi
	rm -f "$f"
	if [ "$1" = host ]; then cp "$HOST_SKSE/$name" "$f" 2>/dev/null; report_judge "$f" "$1" "${USERNAME:-}" "${COMPUTERNAME:-}"
	else vmscp "$VM_SSH:$VM_SKSE/$name" "$f" 2>/dev/null; report_judge "$f" "$1" "$(vmssh 'echo %USERNAME%')" "$(vmssh 'echo %COMPUTERNAME%')"; fi
}

step_final() {
	section "final: both games, the logs, no crash"
	local w
	for w in host vm; do
		[ "$(dc $w ping)" = pong ] && pass "$w: still running" "" || fail "$w: still running" "its dev channel gives no answer"
		expect_no_strays "$w: no stray stand-ins" $w
		log_check $w "$w"
		log_privacy $w "$w"
		report_check $w
	done
	_none_in "host: never saved in the run" 'Save: saving' < "$A_OUT/logdelta-host.txt"
	_none_in "host: never loaded in the run" 'Load: about to load' < "$A_OUT/logdelta-host.txt"
	echo "     vm: loads in the run: $(grep -caE 'Load: about to load' "$A_OUT/logdelta-vm.txt")"
	final_vm_deaths "$([ -s "$A_OUT/logdelta-vm.txt" ] && grep -caE 'about to load .*our player is dead' "$A_OUT/logdelta-vm.txt")"
	crash_scan "final"
}

# Steps in files of their own (steps/<name>.sh), each with its own self-test
declare -F step_forms >/dev/null || . "$RIG/steps/forms.sh"
declare -F step_doors >/dev/null || . "$RIG/steps/doors.sh"
declare -F step_quests >/dev/null || . "$RIG/steps/quests.sh"
declare -F step_jobs >/dev/null || . "$RIG/steps/jobs.sh"
declare -F step_clock >/dev/null || . "$RIG/steps/clock.sh"
declare -F step_loot >/dev/null || . "$RIG/steps/loot.sh"
declare -F step_drops >/dev/null || . "$RIG/steps/drops.sh"
declare -F step_engine >/dev/null || . "$RIG/steps/engine.sh"
declare -F step_away >/dev/null || . "$RIG/steps/away.sh"
declare -F step_reconnect >/dev/null || . "$RIG/steps/reconnect.sh"
declare -F step_mirror >/dev/null || . "$RIG/steps/mirror.sh"
declare -F leg >/dev/null || . "$RIG/steps/ready.sh"
declare -F card_room >/dev/null || . "$RIG/steps/card.sh"
declare -F step_loadprobe >/dev/null || . "$RIG/steps/loadprobe.sh"
declare -F step_swimprobe >/dev/null || . "$RIG/steps/swimprobe.sh"
declare -F gait_stats >/dev/null || . "$RIG/steps/gait-stats.sh"
declare -F step_gaits >/dev/null || . "$RIG/steps/gaits.sh"
declare -F step_pickpocket >/dev/null || . "$RIG/steps/pickpocket.sh"
declare -F step_jail >/dev/null || . "$RIG/steps/jail.sh"
declare -F menu_ids >/dev/null || . "$RIG/steps/menu-read.sh"
declare -F step_menu >/dev/null || . "$RIG/steps/menu.sh"
declare -F step_npcs >/dev/null || . "$RIG/steps/npcs.sh"
declare -F step_npccombat >/dev/null || . "$RIG/steps/npccombat.sh"
declare -F step_actions >/dev/null || . "$RIG/steps/actions.sh"
declare -F step_faces >/dev/null || . "$RIG/steps/faces.sh"
declare -F step_swim >/dev/null || . "$RIG/steps/swim.sh"
declare -F step_ride >/dev/null || . "$RIG/steps/ride.sh"
declare -F step_shots >/dev/null || . "$RIG/steps/shots.sh"
declare -F step_sit >/dev/null || . "$RIG/steps/sit.sh"
declare -F step_peace >/dev/null || . "$RIG/steps/peace.sh"
declare -F step_damage >/dev/null || . "$RIG/steps/damage.sh"
declare -F step_npcspells >/dev/null || . "$RIG/steps/npcspells.sh"
declare -F step_pairs >/dev/null || . "$RIG/steps/pairs.sh"
declare -F step_made >/dev/null || . "$RIG/steps/made.sh"
declare -F step_knocks >/dev/null || . "$RIG/steps/knocks.sh"
declare -F step_stagger >/dev/null || . "$RIG/steps/stagger.sh"
declare -F step_downed >/dev/null || . "$RIG/steps/downed.sh"
declare -F step_talk >/dev/null || . "$RIG/steps/talk.sh"
declare -F step_rewards >/dev/null || . "$RIG/steps/rewards.sh"
declare -F step_claws >/dev/null || . "$RIG/steps/claws.sh"
declare -F step_pickups >/dev/null || . "$RIG/steps/pickups.sh"
declare -F step_traps >/dev/null || . "$RIG/steps/traps.sh"
declare -F step_jumps >/dev/null || . "$RIG/steps/jumps.sh"
declare -F step_travel >/dev/null || . "$RIG/steps/travel.sh"
declare -F step_bring >/dev/null || . "$RIG/steps/bring.sh"
declare -F step_maps >/dev/null || . "$RIG/steps/maps.sh"
declare -F step_newgame >/dev/null || . "$RIG/steps/newgame.sh"

# --- self-test: the steps' reading of the games, both games faked ------------------------------------------------
if [ "${BASH_SOURCE[0]}" = "$0" ] && [ "${1:-}" = selftest ]; then
	bad=0; d=$(mktemp -d); CHECKS=$d; A_OUT=$d/run; a_init stepstest >/dev/null
	t() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got [$2] want [$3]"; bad=1; fi; }
	sleep() { :; }; lock_keepalive() { :; }
	# replies in the formats the plugin writes (LocalPlayer::Describe, RemotePlayers::Describe, Session::Describe, Strays)
	WHERE='cell=00000000 world=0000003C pos=(17225,-47204,-128) heading=1.000 speed=0 graphSpeed=0 dir=0 pitch=0 flags=0x00 graphSprint=0 graphSneak=0 menus=HUD_Menu modal=0'
	STANDINS='players=1 standins=1 leaving=0 (disabled=0 deleted=0) driven speed=10 direction=10 channels=2 from=hook | player 2 standin=FF0008AE placed=1 dressed=1 at=(17230,-47200,-128) heading=1.000 target=(17230,-47200,-128) speed=0 dir=0.000 flags=0x00 graphSpeed=0 graphDir=0.000 graphSampled=0 shown=---- drawn=10 refused=0 taken=1 states=5 newest=(17230,-47200,-128) in 0000003C dist=6 named=friend aimed=0 talk=0 blocked=1 silent=1 hushed=0'
	# a stand-in taken away (a save, out of range): its id 0, no place, its count of placements unchanged
	TAKEN='players=1 standins=0 leaving=1 (disabled=1 deleted=0) driven speed=10 direction=10 channels=2 from=hook | player 2 standin=00000000 placed=1 dressed=0 at=none target=(17230,-47200,-128) speed=0 dir=0.000 flags=0x00 graphSpeed=none graphDir=none graphSampled=none shown=---- drawn=10 refused=0 taken=1 states=5 newest=(17230,-47200,-128) in 0000003C dist=6 named=none aimed=0'
	NEVER='players=1 standins=0 leaving=0 (disabled=0 deleted=0) driven speed=0 direction=0 channels=2 from=hook | player 2 standin=00000000 placed=0 dressed=0 at=none target=none graphSpeed=none graphDir=none graphSampled=none shown=---- drawn=0 refused=0 taken=0 states=0 newest=none dist=? named=none aimed=0'
	# At rest, on a healthy round's own reply (its sprint leg's line up to dressed=, and the flags of another reply of that
	# round, the log keeps no whole one): two rounds passed on it, then the check failed on it for wanting nothing
	REST='players=1 standins=1 leaving=2 (disabled=0 deleted=2 held=0) lost=0 (back=0) driven speed=7375 direction=7375 pitch=7375 flight=0 channels=1 from=hook | player 2 standin=FF0008BE placed=1 dressed=1 at=(18570,-47270,-141) graphSpeed=0 graphDir=0.000 graphSampled=0 shown=----- stride=none drawn=9290 refused=0 taken=4 states=5'
	rs() { ( dc() { echo "$REPLY_NOW"; }; REPLY_NOW=$1; rest_no_sprint "leg" vm | cut -d' ' -f1 ); }
	t "at rest: a healthy round's reading passes" "$(rs "$REST")" PASS
	t "at rest: a stand-in still sprinting fails" "$(rs "${REST/shown=-----/shown=m-r--}")" FAIL
	t "at rest: no reply fails, never none" "$(rs "")$(rs "error: no game")$(rs "players=0 standins=0")" FAILFAILFAIL
	# wait_until: the count of tries bounds it (sleep does nothing here), and the clock too: a check that burns 40 s (a
	# dead game's dev channel timing out) ends a 5-try wait after the first try that passes 2 * 5 + 30 s
	WU=$d/wu; echo 0 > "$WU"
	_wu_try() { echo $(($(cat "$WU") + 1)) > "$WU"; return 1; }
	wait_until 5 _wu_try; t "wait_until: tries, then one last" "$(cat "$WU")" 6
	echo 0 > "$WU"; _wu_slow() { _wu_try; SECONDS=$((SECONDS + 40)); return 1; }
	wait_until 5 _wu_slow; t "wait_until: a slow check ends it by the clock" "$(cat "$WU")" 1
	t "wait_until: passes when the check does" "$(wait_until 5 true && echo yes)" yes
	t "runtime_judge: AE on 1.7.104" "$(runtime_judge host 1.7.104.0 AE 0 | grep -c '^PASS')" 2
	t "runtime_judge: SE on 1.7.104 fails" "$(runtime_judge host 1.7.104.0 SE 0 | grep -c '^FAIL')" 1
	t "runtime_judge: a feature off on AE fails" "$(runtime_judge host 1.7.104.0 AE 2 | grep -c '^FAIL')" 1
	t "runtime_judge: SE on 1.5.97, all on" "$(runtime_judge vm 1.5.97.0 SE 0 | grep -c '^PASS')" 2
	t "runtime_judge: SE on 1.5.97, some off, warns" "$(runtime_judge vm 1.5.97.0 SE 3 | grep -c '^WARN')" 1
	t "runtime_judge: an old build without runtime= fails" "$(runtime_judge vm 1.7.104.0 '' '' | grep -c '^FAIL')" 2
	snd() { ( A_OUT=$d/snd$RANDOM; mkdir -p "$A_OUT"; a_init snd >/dev/null; _log_fetch() { mkdir -p "$2"; echo "$SND" > "$2/0.log"; }; SND=$2; VM_NO_AUDIO=$3; sound_check "$1" | cut -d' ' -f1 ); }
	SL="[1] [1] [I] Config: the game's sound is"
	t "sound: on passes" "$(snd vm "$SL on ([Audio] bEnableAudio)" 0)" PASS
	t "sound: off in the VM is the rig's, by name" "$(snd vm "$SL off ([Audio] bEnableAudio)" 0)" RIG
	t "sound: off as asked is a WARN" "$(snd vm "$SL off ([Audio] bEnableAudio)" 1)" WARN
	t "sound: off in the host is never as asked" "$(snd host "$SL off ([Audio] bEnableAudio)" 1)" RIG
	t "sound: a log that does not say is no pass" "$(snd vm "nothing here" 0)" RIG
	t "in_world" "$(dc() { echo "$WHERE"; }; in_world host && echo yes)" yes
	t "in_world: a modal box is not" "$(dc() { echo "${WHERE/modal=0/modal=1}"; }; in_world host || echo no)" no
	t "in_world: the main menu is not" "$(dc() { echo 'not in world menus=Main_Menu modal=0'; }; in_world host || echo no)" no
	# menus a player works in, and standing up by real input: a fake player whose B shuts the menu up (or, with none,
	# opens the Tween Menu, as the game's B does), whose left stick click toggles its sneak unless a menu is up (the
	# press goes to the menu), and whose where says both. SU_STICK=0: a click that never takes; SU_STUCK=1: a menu B
	# does not shut. Each press is counted.
	t "menu_up: only the HUD is none" "$(menu_up "$WHERE" || echo no)" no
	t "menu_up: the Tween Menu" "$(menu_up "${WHERE/menus=HUD_Menu/menus=HUD_Menu,TweenMenu}" && echo yes)" yes
	t "menu_up: the Dialogue Menu, first in the list" "$(menu_up "${WHERE/menus=HUD_Menu/menus=Dialogue_Menu,HUD_Menu}" && echo yes)" yes
	t "menu_up: a modal one" "$(menu_up "${WHERE/modal=0/modal=1}" && echo yes)" yes
	t "sneaks: flags bit 0" "$(sneaks "${WHERE/flags=0x00/flags=0x05}" && echo yes),$(sneaks "${WHERE/flags=0x00/flags=0x04}" || echo no),$(sneaks 'not in world menus=none modal=0' || echo no)" yes,no,no
	SU=$d/su
	su_fake() { mkdir -p "$SU"; echo "$1" > "$SU/sneak"; echo "${2:-}" > "$SU/menu"; : > "$SU/presses"; SU_STICK=${3:-1}; SU_STUCK=${4:-0}; }
	su_run() {
		( dc() {
			local m s; m=$(cat "$SU/menu"); s=$(cat "$SU/sneak")
			case "$2" in
				where) echo "${WHERE/flags=0x00/flags=0x0$s}" | sed "s/menus=HUD_Menu/menus=HUD_Menu${m:+,$m}/" ;;
				'pad button b') echo b >> "$SU/presses"; if [ -z "$m" ]; then echo TweenMenu > "$SU/menu"; elif [ "$SU_STUCK" != 1 ]; then : > "$SU/menu"; fi; echo "button b" ;;
				'pad button ls 150') echo ls >> "$SU/presses"; [ -z "$m" ] && [ "$SU_STICK" = 1 ] && echo $((1 - s)) > "$SU/sneak"; echo "button ls" ;;
			esac
		}; "$@" ) && echo ok || echo no
	}
	su_left() { echo "$(cat "$SU/sneak"),$(cat "$SU/menu"),$(tr '\n' ' ' < "$SU/presses")"; }
	su_fake 1; t "stand_up: a sneaking player in the world: one click" "$(su_run stand_up host),$(su_left)" "ok,0,,ls "
	su_fake 0; t "stand_up: one standing already: no press at all" "$(su_run stand_up host),$(su_left)" "ok,0,,"
	su_fake 1 ContainerMenu; t "stand_up: the pockets still open: B shuts them, then the click" "$(su_run stand_up host),$(su_left)" "ok,0,,b ls "
	su_fake 1; su_run dc host 'pad button b' >/dev/null
	t "stand_up: B with no menu up opened the Tween Menu (the old pickpocket end); it is shut, then the click" "$(su_run stand_up host),$(su_left)" "ok,0,,b b ls "
	su_fake 1 TweenMenu 1 1; t "stand_up: a menu that stays up: no click, 1" "$(su_run stand_up host),$(su_left)" "no,1,TweenMenu,b b b b "
	su_fake 1 "" 0; t "stand_up: a click that never takes: three, then 1" "$(su_run stand_up host),$(su_left)" "no,1,,ls ls ls "
	su_fake 0 InventoryMenu; t "shut_menus: B until none is up, never once more" "$(su_run shut_menus host),$(su_left)" "ok,0,,b "
	t "stand_why: its sneak and menus" "$(dc() { echo "${WHERE/menus=HUD_Menu/menus=HUD_Menu,TweenMenu}"; }; stand_why host)" "flags=0x00 graphSneak=0 menus=HUD_Menu,TweenMenu modal=0 "
	# close_boxes: a tutorial box (`where` modal=1) closed with `boxes close` is a HEAL; a box it does not close is not
	fb() {  # fb <boxes close reply> <where after it>: the game's replies; the box is up until boxes close is asked
		FB=$(mktemp); FB_REPLY=$1; FB_AFTER=$2
		dc() { case "$2" in where) if [ -s "$FB" ]; then echo "$FB_AFTER"; else echo "${WHERE/menus=HUD_Menu modal=0/menus=HUD_Menu,Tutorial_Menu modal=1}"; fi ;;
			'boxes close') echo asked > "$FB"; echo "$FB_REPLY" ;; *) echo ok ;; esac; }
	}
	o=$( ( A_OUT=$d/cb1; mkdir -p "$A_OUT"; a_init cb >/dev/null; fb 'closed=Tutorial_Menu left=none tutorials=off' "$WHERE"; close_boxes host "state before npcs: host in the world" && echo closed ) 2>&1 )
	t "close_boxes: a tutorial box closed is a HEAL" "$(grep -c '^HEAL state before npcs: host in the world: host: the game.s Tutorial_Menu box closed' <<<"$o"),$(grep -c '^closed$' <<<"$o")" 1,1
	o=$( ( A_OUT=$d/cb2; mkdir -p "$A_OUT"; a_init cb >/dev/null; fb 'closed=none left=MessageBoxMenu tutorials=off' "$WHERE"; close_boxes host "x" || echo kept ) 2>&1 )
	t "close_boxes: a message box is not closed, and said" "$(grep -c '^HEAL' <<<"$o"),$(grep -c 'no box closed (boxes close: closed=none left=MessageBoxMenu' <<<"$o"),$(grep -c '^kept$' <<<"$o")" 0,1,1
	o=$( ( A_OUT=$d/cb3; mkdir -p "$A_OUT"; a_init cb >/dev/null; fb 'closed=Tutorial_Menu left=none tutorials=off' "${WHERE/modal=0/modal=1}"; close_boxes host "x" || echo kept ) 2>&1 )
	t "close_boxes: a box still up after it is not a HEAL" "$(grep -c '^HEAL' <<<"$o"),$(grep -c 'left a box open' <<<"$o"),$(grep -c '^kept$' <<<"$o")" 0,1,1
	o=$( ( A_OUT=$d/cb4; mkdir -p "$A_OUT"; a_init cb >/dev/null; fb x x; dc() { case "$2" in where) echo 'not in world menus=Main_Menu modal=0' ;; *) echo "asked $2" ;; esac; }; close_boxes host "x" || echo kept ) 2>&1 )
	t "close_boxes: at the main menu nothing is asked" "$(grep -c 'asked' <<<"$o"),$(grep -c '^kept$' <<<"$o")" 0,1
	o=$( ( A_OUT=$d/cb5; mkdir -p "$A_OUT"; a_init cb >/dev/null; fb 'error: unknown command '"'"'boxes'"'"' (try help)' "$WHERE"; close_boxes host "x" || echo kept ) 2>&1 )
	t "close_boxes: an older plugin without boxes is no HEAL" "$(grep -c '^HEAL' <<<"$o"),$(grep -c '^kept$' <<<"$o")" 0,1
	t "pos_of" "$(dc() { echo "$WHERE"; }; pos_of host)" "17225 -47204 -128"
	t "standin_at: the stand-in's own place" "$(dc() { echo "$STANDINS"; }; standin_at host)" "17230 -47200 -128"
	t "placed" "$(dc() { echo "$STANDINS"; }; placed host && echo yes)" yes
	t "placed: placed again (placed=2, a count) is placed" "$(dc() { echo "${STANDINS/placed=1/placed=2}"; }; placed host && echo yes)" yes
	t "placed: taken away (standin=00000000 at=none, placed=1) is not" "$(dc() { echo "$TAKEN"; }; placed host || echo no)" no
	t "placed: never placed is not" "$(dc() { echo "$NEVER"; }; placed host || echo no)" no
	t "placements: the count" "$(dc() { echo "${STANDINS/placed=1/placed=3}"; }; placements host)" 3
	# standins_live and save_kept_check (the VM's save: its stand-in stays, one in each game)
	t "standins_live: presetActors less held" "$(dc() { echo "strays=0 standins=1 held=1 presetActors=2 FF000A9D(ours,handle=1)"; }; standins_live host)" 1
	t "standins_live: a friend standing there twice" "$(dc() { echo "strays=1 standins=1 held=0 presetActors=2"; }; standins_live host)" 2
	t "standins_live: no reply is not a number" "$(dc() { echo "error: no"; }; standins_live host | cut -c1-2)" "?("
	KEPT="${STANDINS/placed=1/placed=1 keptLastSave=1 savingFlags=0}"
	o=$( ( A_OUT=$d/sk1; mkdir -p "$A_OUT"; a_init sk >/dev/null; dc() { echo "$KEPT"; }; save_kept_check vm "$(field standin "$STANDINS")" 1 ) 2>&1 )
	t "save_kept_check: the same stand-in, not placed again, kept, flags off: all pass" "$(grep -c '^PASS' <<<"$o"),$(grep -c '^FAIL' <<<"$o")" 4,0
	o=$( ( A_OUT=$d/sk2; mkdir -p "$A_OUT"; a_init sk >/dev/null; dc() { echo "${KEPT/placed=1/placed=2}" | sed 's/keptLastSave=1/keptLastSave=0/'; }; save_kept_check vm "$(field standin "$STANDINS")" 1 ) 2>&1 )
	t "save_kept_check: taken out and placed again (the old way) fails twice" "$(grep -c '^FAIL' <<<"$o")" 2
	o=$( ( A_OUT=$d/sk3; mkdir -p "$A_OUT"; a_init sk >/dev/null; dc() { echo "${KEPT/savingFlags=0/savingFlags=2}"; }; save_kept_check vm "$(field standin "$STANDINS")" 1 ) 2>&1 )
	t "save_kept_check: a flag left on fails" "$(grep -c '^FAIL.*savingFlags' <<<"$o")" 1
	o=$( ( A_OUT=$d/sk4; mkdir -p "$A_OUT"; a_init sk >/dev/null; dc() { echo "$KEPT"; }; save_kept_check vm FF00FFFF 1 ) 2>&1 )
	t "save_kept_check: another stand-in after the save fails" "$(grep -c '^FAIL.*the same one' <<<"$o")" 1
	# gone_in: deleted stand-ins the game still holds (leaving=deleted) are gone; one disabled or still waiting is not
	G='players=0 standins=0 leaving=3 (disabled=0 deleted=3) driven speed=10 direction=10 channels=2 from=hook'
	t "gone: no friend, deleted ones held (leaving=3 deleted=3)" "$(gone_in "$G" && echo yes)" yes
	t "gone: one disabled, not yet deleted, is not" "$(gone_in "${G/(disabled=0 deleted=3)/(disabled=1 deleted=2)}" || echo no)" no
	t "gone: one waiting for its disable is not" "$(gone_in "${G/(disabled=0 deleted=3)/(disabled=0 deleted=2)}" || echo no)" no
	H='players=0 standins=0 leaving=8 (disabled=0 deleted=7 held=1) lost=0 (back=0) driven speed=10'
	t "gone: one held in a detached cell is out of sight (leaving=8 deleted=7 held=1)" "$(gone_in "$H" && echo yes)" yes
	t "gone: one waiting and not held is not (held=0)" "$(gone_in "${H/held=1/held=0}" || echo no)" no
	t "gone: a friend still there is not" "$(gone_in "${G/players=0/players=1}" || echo no)" no
	t "gone: a stand-in still placed is not" "$(gone_in "${G/standins=0/standins=1}" || echo no)" no
	t "gone: the 2026-11-22 rig reply after a leave" "$(gone_in 'players=0 standins=0 leaving=4 (disabled=0 deleted=4) driven speed=1 direction=1 channels=2 from=hook' && echo yes)" yes
	# space_in: the world outside, the cell inside
	t "space_in: outside" "$(space_in "$WHERE")" "world 0000003C"
	t "space_in: inside" "$(space_in 'cell=0001A26F world=00000000 pos=(1,2,3) heading=0 modal=0')" "cell 0001A26F"
	t "space_in: two interiors differ" "$([ "$(space_in 'cell=0001A26F world=00000000 pos=(1,2,3)')" = "$(space_in 'cell=00016BCF world=00000000 pos=(1,2,3)')" ] || echo differ)" differ
	t "space_in: not in the world" "$(space_in 'not in world menus=Main_Menu')" ""
	# angle_diff: radians, wrapped
	t "angle_diff: near" "$(angle_diff 1.000 1.050)" 0.050
	t "angle_diff: across 0" "$(angle_diff 0.100 6.200)" 0.183
	t "angle_diff: opposite" "$(angle_diff 0 3.14159)" 3.142
	t "angle_diff: not a number" "$(angle_diff none 1)" ""
	# guard_rate: the frame rate from two reads of ticks 3 s apart (the clock faked: each read takes 0.75 s)
	rate_case() {  # rate_case <host ticks per read> <vm ticks per read>: the guard's checks, one line
		local rcd; rcd=$(mktemp -d); echo 0 > "$rcd/clock"; echo 0 > "$rcd/host"; echo 0 > "$rcd/vm"
		_now_ns() { local c; c=$(cat "$rcd/clock"); echo $((c + 750000000)) > "$rcd/clock"; echo "$c"; }
		RATE_STEP_host=$1; RATE_STEP_vm=$2
		dc() { local n v=RATE_STEP_$1; n=$(cat "$rcd/$1"); echo $((n + ${!v})) > "$rcd/$1"; echo "skyrimcoop protocol=3 game=1.7.104.0 ticks=$n steam=ready"; }
		guard_rate x && echo "ran"; tick_rates; rm -rf "$rcd"
	}
	sd=$d/rate1; mkdir -p "$sd"; o=$( ( A_OUT=$sd; a_init rate >/dev/null; rate_case 180 165 ) 2>&1 )
	t "guard_rate: 60 and 55 ticks/s run the step" "$(grep -c '^ran$' <<<"$o")" 1
	t "tick_rates: the rates" "$(tail -1 <<<"$o")" "host=60 vm=55"
	sd=$d/rate2; mkdir -p "$sd"; o=$( ( A_OUT=$sd; a_init rate >/dev/null; rate_case 180 21 ) 2>&1 )
	t "guard_rate: a VM at 7 ticks/s is a rig fault, not the mod's FAIL" "$(grep -c '^RIGFAULT .*vm runs at 7 ticks/s' <<<"$o")" 1
	t "guard_rate: ... and the step is not run" "$(grep -c '^ran$' <<<"$o")" 0
	t "guard_rate: ... no FAIL" "$(grep -c '^FAIL' <<<"$o")" 0
	t "welcomed" "$(dc() { echo 'role=friend connection=up welcomed=1 player=2 host=1 players=1 sent=5 received=9 looksSent=1 rtt=40 serverPlayers=- lastEnd=none'; }; welcomed vm && echo yes)" yes
	t "welcomed: connecting is not" "$(dc() { echo 'role=friend connection=connecting welcomed=0 player=0'; }; welcomed vm || echo no)" no
	t "shown_has sneak" "$(shown_has s 'x shown=ms-- drawn=1' && echo yes)" yes
	t "shown_has jump: no" "$(shown_has j 'x shown=m--- drawn=1' || echo no)" no
	printf '%s\n' i,mx,my,mz,mspeed,sx,sy,sz,sgraph 1,0,0,0,0,0,0,0,0 2,0,100,0,300,0,60,0,250 3,0,300,0,300,0,260,0,250 4,0,500,0,300,0,460,0,none 5,0,700,0,0,0,690,0,0 > "$d/legs.csv"
	st=$(move_stats "$d/legs.csv")
	t "move_stats: moved" "$(field moved "$st")" 700
	t "move_stats: the stand-in's way" "$(field smoved "$st")" 690
	t "move_stats: follow %" "$(field follow "$st")" 99
	t "move_stats: mean" "$(field mean "$st")" 26
	t "move_stats: max" "$(field max "$st")" 40
	t "move_stats: moving samples" "$(field moving "$st")" 3
	t "leg_target: counted from the player" "$(leg_target 0 700 '100.4 -200 5')" "100 500"
	t "leg_target: a place" "$(leg_target @17290 -47347 '100 -200 5')" "17290 -47347"
	t "sprint_press: not before the player runs" "$(dc() { echo "button $2"; }; sprint_press vm 'speed=20 graphSprint=0'; echo "$SPRINT_REPLY")" ""
	t "sprint_press: a running player gets the press" "$(dc() { echo "button $2"; }; sprint_press vm 'speed=370 graphSprint=0'; echo "$SPRINT_REPLY")" "button pad button lb 150"
	t "sprint_press: not while the player still turns onto the leg" "$(dc() { echo "button $2"; }; sprint_press vm 'speed=342 dir=31 graphSprint=0'; echo "$SPRINT_REPLY")" ""
	t "sprint_press: one who runs nearly the way they face gets it" "$(dc() { echo "button $2"; }; sprint_press vm 'speed=342 dir=246 graphSprint=0'; echo "$SPRINT_REPLY")" "button pad button lb 150"
	t "sprint_press: one who runs 25 degrees off the way they face gets it" "$(dc() { echo "button $2"; }; sprint_press vm 'speed=342 dir=238 graphSprint=0'; echo "$SPRINT_REPLY")" "button pad button lb 150"
	t "sprint_press: none 33 degrees off (the stick's side part past fSprintStopThreshold: +761490 ends it)" "$(dc() { echo "button $2"; }; sprint_press vm 'speed=342 dir=232 graphSprint=0'; echo "$SPRINT_REPLY")" ""
	t "sprint_press: presses are counted" "$(dc() { echo "button $2"; }; SPRINT_PRESSED=0; SPRINT_PRESSES=0; sprint_press vm 'speed=370 dir=0 graphSprint=0'; echo "$SPRINT_PRESSES")" 1
	t "sprint_press: none while the sprint is asked for and not shown yet" "$(dc() { echo "button $2"; }; sprint_press vm 'speed=342 dir=0 graphSprint=0 sprintAsked=1'; echo "$SPRINT_REPLY")" ""
	printf 'h\n1,0,0,0,300,0,0,0,300,0,m---,unseen\n2,9,0,0,300,9,0,0,300,0,m---,60\n3,18,0,0,300,18,0,0,300,0,m---,0\n' > "$d/unseen.csv"
	t "move_stats: legs out of view are not judged" "$(st=$(move_stats "$d/unseen.csv" | tr '\n' ' '); echo "$(field moving "$st"),$(field legs "$st"),$(field unseen "$st")")" 3,50,1
	t "legs_seen: never in view is a rig fault" "$(legs_seen legs 'moving=5 legs=0 unseen=5' | grep -c '^RIG')" 1
	t "legs_seen: in view and still is a FAIL" "$(legs_seen legs 'moving=5 legs=0' | grep -c '^FAIL')" 1
	t "sprint_press: a sprinting player gets none (it would end the sprint)" "$(dc() { echo "button $2"; }; sprint_press vm 'speed=500 graphSprint=1'; echo "$SPRINT_REPLY")" ""
	t "sprint_press: no second press within 0.7 s" "$(dc() { echo "button $2"; }; sprint_press vm 'speed=370 graphSprint=0'; sprint_press vm 'speed=370 graphSprint=0'; echo "$SPRINT_REPLY")" ""
	t "move_stats: legs % (a 'none' graph read counts as still)" "$(field legs "$st")" 67
	printf 'i,mx,my,mz,mspeed,sx,sy,sz,sgraph\n' > "$d/none.csv"
	t "move_stats: no samples" "$(field n "$(move_stats "$d/none.csv")")" 0
	STRAYS_WAIT=0
	# step_see on two faked games: good replies pass, a stand-in far off and a stray fail
	fake() {  # fake <standins> <strays>: both games give these replies
		FS_STANDINS=$1; FS_STRAYS=$2; FS_N=$(mktemp); echo 0 > "$FS_N"   # a file: each reply is read in a subshell
		dc() { local n; case "$2" in where) echo "$WHERE";; standins) echo "$FS_STANDINS";; strays) echo "$FS_STRAYS";;
			'session status') n=$(( $(cat "$FS_N") + 30 )); echo "$n" > "$FS_N"; echo "role=x connection=up welcomed=1 received=$n";; *) echo ok;; esac; }
	}
	sd=$d/see1; mkdir -p "$sd"; o=$( ( A_OUT=$sd; a_init see >/dev/null; fake "$STANDINS" 'strays=0 standins=1 presetActors=1'; step_see; a_summary ) 2>&1 ); r=$?
	t "step_see: good replies pass" "$r" 0
	t "step_see: ... both ways" "$(grep -c '^PASS .*: the stand-in stands where' <<<"$o")" 2
	sd=$d/see2; mkdir -p "$sd"; o=$( ( A_OUT=$sd; a_init see >/dev/null; fake "${STANDINS/at=(17230,-47200,-128)/at=(17600,-47200,-128)}" 'strays=1 standins=1 presetActors=2 FF000900'; step_see; a_summary ) 2>&1 ); r=$?
	t "step_see: a stand-in 375 u off fails" "$(grep -c '^FAIL .*the stand-in stands where.*375 u, more than 60' <<<"$o")" 2
	t "step_see: a stray fails" "$(grep -c '^FAIL .*no stray stand-ins' <<<"$o")" 2
	sd=$d/see4; mkdir -p "$sd"; o=$( ( A_OUT=$sd; a_init see >/dev/null; fake "${STANDINS/talk=0 blocked=1/talk=1 blocked=0}" 'strays=0 standins=1 presetActors=1'; step_see; a_summary ) 2>&1 )
	t "step_see: a stand-in the game offers talk with fails" "$(grep -c '^FAIL .*offers no talk with the stand-in' <<<"$o")" 2
	t "step_see: ... and one whose activation is open" "$(grep -c '^FAIL .*activation is blocked' <<<"$o")" 2
	sd=$d/see5; mkdir -p "$sd"; o=$( ( A_OUT=$sd; a_init see >/dev/null; fake "${STANDINS/silent=1/silent=0}" 'strays=0 standins=1 presetActors=1'; step_see; a_summary ) 2>&1 )
	t "step_see: a stand-in that may speak of itself fails" "$(grep -c '^FAIL .*never speaks of itself' <<<"$o")" 2
	OUT='FF000AB3(handle=0,cell=00000000,attached=0,3d=0,refs=1)' OURS='FF000993(ours,handle=1,cell=00009C4D,attached=1,3d=1,refs=9)'
	t "strays: an object out of the world is not in it" "$(strays_in_world "strays=1 standins=1 presetActors=2 $OUT $OURS")" 0
	t "strays: one with a cell is" "$(strays_in_world "strays=1 standins=1 presetActors=2 ${OUT/cell=00000000/cell=00009C4D} $OURS")" 1
	# f10 run A's final step: two friends' stand-ins on their way out, held for their detached cells (Retire::MayTouch)
	HELD='FF000ED9(held,handle=1,cell=000371DD,attached=0,3d=1,refs=2) FF000ED0(held,handle=1,cell=000371DE,attached=0,3d=1,refs=2)'
	t "strays: held ones (left for the game to take with their cells) are not strays" "$(strays_in_world "strays=0 standins=1 held=2 presetActors=3 $OURS $HELD")" 0
	dc() { echo "strays=0 standins=1 held=2 presetActors=3 $OURS $HELD"; }
	o=$( ( A_OUT=$d/str0; mkdir -p "$A_OUT"; a_init x >/dev/null; expect_no_strays "host: none" host ) 2>&1 )
	t "strays: held ones pass (strays=0 held=2)" "$(grep -c '^PASS host: none' <<<"$o")" 1
	dc() { echo "strays=1 standins=1 presetActors=2 $OUT $OURS"; }
	o=$( ( A_OUT=$d/str1; mkdir -p "$A_OUT"; a_init x >/dev/null; expect_no_strays "host: none" host ) 2>&1 )
	t "strays: one out of the world is a WARN" "$(grep -c '^WARN' <<<"$o"),$(grep -c '^FAIL' <<<"$o")" 1,0
	dc() { echo "strays=1 standins=1 presetActors=2 ${OUT/handle=0/handle=1} $OURS"; }
	o=$( ( A_OUT=$d/str2; mkdir -p "$A_OUT"; a_init x >/dev/null; expect_no_strays "host: none" host ) 2>&1 )
	t "strays: one in the world fails, with the whole reply" "$(grep -c '^FAIL host: none: strays=1 .*FF000AB3' <<<"$o")" 1
	sd=$d/see3; mkdir -p "$sd"; o=$( ( A_OUT=$sd; a_init see >/dev/null; fake "$NEVER" 'strays=0'; step_see; a_summary ) 2>&1 )
	t "step_see: a stand-in never placed fails" "$(grep -c '^FAIL .*a stand-in of the .* is placed' <<<"$o")" 2
	sd=$d/see3b; mkdir -p "$sd"; o=$( ( A_OUT=$sd; a_init see >/dev/null; fake "$TAKEN" 'strays=0'; step_see; a_summary ) 2>&1 )
	t "step_see: a stand-in taken away (placed=1 still) fails" "$(grep -c '^FAIL .*a stand-in of the .* is placed' <<<"$o")" 2
	sd=$d/see4; mkdir -p "$sd"; o=$( ( A_OUT=$sd; a_init see >/dev/null; fake "${STANDINS/heading=1.000/heading=2.571}" 'strays=0 standins=1 presetActors=1'; step_see; a_summary ) 2>&1 )
	t "step_see: a stand-in facing another way fails, both ways" "$(grep -c '^FAIL .*the stand-in faces the way.*1.571 rad' <<<"$o")" 2
	t "step_see: ... and only that fails" "$(grep -c '^FAIL ' <<<"$o")" 2
	# move_stats: the sprint columns
	printf '%s\n' i,mx,my,mz,mspeed,sx,sy,sz,sgraph,msprint,sshown 1,0,0,0,400,0,0,0,300,1,m--- 2,0,100,0,600,0,60,0,500,1,m-r- 3,0,300,0,600,0,260,0,500,1,m-r- 4,0,500,0,600,0,460,0,500,1,m-r- 5,0,700,0,0,0,690,0,0,0,---- > "$d/sprint.csv"
	st=$(move_stats "$d/sprint.csv")
	t "move_stats: sprinting samples" "$(field sprinting "$st")" 4
	t "move_stats: the stand-in shows the sprint (%)" "$(field sprintshown "$st")" 75
	t "move_stats: no sprint shown while not sprinting" "$(field falsesprint "$st")" 0
	printf '%s\n' i,mx,my,mz,mspeed,sx,sy,sz,sgraph,msprint,sshown 1,0,0,0,300,0,0,0,300,0,m-r- 2,0,100,0,300,0,60,0,300,0,m--- 3,0,200,0,300,0,160,0,300,0,m--- 4,0,300,0,300,0,260,0,300,0,m-r- > "$d/falsesprint.csv"
	t "move_stats: a sprint shown while its friend runs (%)" "$(field falsesprint "$(move_stats "$d/falsesprint.csv")")" 50
	t "move_stats: the mover never sprinted" "$(field sprinting "$(move_stats "$d/falsesprint.csv")")" 0
	# sprint_judge: enough samples are judged; one sprinting sample (shown late) or none is RIG, never FAIL
	sj() { local sd=$d/sj$1; mkdir -p "$sd"; ( A_OUT=$sd; a_init sj >/dev/null; sprint_judge "vm leg 2 (sprint)" vm "$(move_stats "$2")"; a_summary ) 2>&1; }
	o=$(sj 1 "$d/sprint.csv"); t "sprint_judge: 4 samples, 75% shown, passes" "$(grep -c '^PASS .*sprints while its friend sprints' <<<"$o"),$(grep -c '^FAIL ' <<<"$o")" 1,0
	printf '%s
' i,mx,my,mz,mspeed,sx,sy,sz,sgraph,msprint,sshown 1,0,0,0,400,0,0,0,300,0,m--- 2,0,100,0,600,0,60,0,500,1,m--- 3,0,300,0,600,0,260,0,500,0,m-r- 4,0,500,0,0,0,490,0,0,0,---- > "$d/onesprint.csv"
	o=$(sj 2 "$d/onesprint.csv"); t "sprint_judge: one sprinting sample, not shown yet, is RIG and not FAIL" "$(grep -c '^RIG .*too few sprinting samples (1' <<<"$o"),$(grep -c '^FAIL ' <<<"$o")" 1,0
	o=$(sj 3 "$d/falsesprint.csv"); t "sprint_judge: no sprinting sample is RIG" "$(grep -c '^RIG .*never read 1' <<<"$o"),$(grep -c '^FAIL ' <<<"$o")" 1,0
	sjp() { local sd=$d/sjp$1; mkdir -p "$sd"; ( A_OUT=$sd; a_init sj >/dev/null; sprint_judge "vm leg 2 (sprint)" vm "$(move_stats "$2")" "$3"; a_summary ) 2>&1; }
	o=$(sjp 1 "$d/falsesprint.csv" 0); t "sprint_judge: no sprint and no press says lb was never pressed" "$(grep -c '^RIG .*lb never pressed' <<<"$o"),$(grep -c 'lb pressed' <<<"$o")" 1,0
	o=$(sjp 2 "$d/falsesprint.csv" 3); t "sprint_judge: no sprint after presses says how many" "$(grep -c '^RIG .*lb pressed 3 time(s) while it ran' <<<"$o")" 1
	o=$(sjp 3 "$d/sprint.csv" 0); t "sprint_judge: a sprint with no press of ours is judged all the same" "$(grep -c '^PASS .*sprints while its friend sprints' <<<"$o")" 1
	printf '%s
' i,mx,my,mz,mspeed,sx,sy,sz,sgraph,msprint,sshown 1,0,0,0,600,0,0,0,500,1,m--- 2,0,100,0,600,0,60,0,500,1,m--- 3,0,300,0,600,0,260,0,500,1,m--- 4,0,500,0,600,0,460,0,500,1,m-r- 5,0,700,0,600,0,660,0,500,1,m--- > "$d/sprintnotshown.csv"
	o=$(sj 4 "$d/sprintnotshown.csv"); t "sprint_judge: 5 samples, 20% shown, fails" "$(grep -c '^FAIL .*sprints while its friend sprints.*20' <<<"$o")" 1
	# no player downed: the shield given and taken back (wounds healed first), and the watch of the host's `downed`
	DN=$d/dn; mkdir -p "$DN"
	t "shield: given" "$(dc() { echo "$2"; }; shield_on vm)" "console player.modav health 5000"
	t "shield: none given, none taken back" "$(dc() { echo "$2"; }; say() { :; }; shield_off host; echo done)" "done"
	t "shield: one given, one taken back" "$(dc() { [ "$2" = actions ] && echo "hp=5100.0/5100.0" || echo "$2"; }; say() { :; }; shield_on vm >/dev/null; shield_off vm; shield_off vm; echo "${SHIELD_GIVEN[vm]}")" "0"
	t "shield: taken back, wounds healed first" "$(dc() { [ "$2" = actions ] && echo "hp=5100.0/5100.0" || echo "$2"; }; SHIELD_GIVEN[host]=1; shield_off host 300 | tr '\n' ';')" "" # replies thrown away
	t "shield: the order" "$(dc() { echo "$2" >> "$DN/order"; [ "$2" = actions ] && echo "hp=600.0/600.0"; }; SHIELD_GIVEN[host]=1; shield_off host 300; tr '\n' ';' < "$DN/order")" "console player.restoreav health 600;actions;console player.modav health -300;"
	t "shield: not taken back from a player without it (a load since)" "$(dc() { case $2 in actions) echo "actions hooked=1 hp=100.0/100.0 | player 2";; *) echo "$2" >> "$DN/order2";; esac; }; say() { :; }; SHIELD_GIVEN[vm]=1; shield_off vm; tr '\n' ';' < "$DN/order2")" "console player.restoreav health 10000;"
	t "shield: taken back from a player with it" "$(dc() { case $2 in actions) echo "actions hooked=1 hp=5100.0/5100.0 | player 2";; *) echo "$2" >> "$DN/order3";; esac; }; SHIELD_GIVEN[vm]=1; shield_off vm; tr '\n' ';' < "$DN/order3")" "console player.restoreav health 10000;console player.modav health -5000;"
	t "shield: a WARN when its actions give no hp, taken back unchecked" "$(dc() { echo "$2"; }; SHIELD_GIVEN[vm]=1; shield_off vm | grep -c "^WARN shield: the vm.s player.s most health")" "1"
	t "shield: one the console refused is not counted, nor taken back" "$(dc() { echo "$1 $2" >> "$DN/ref"; echo "error: not in the world"; }; shield_on vm >/dev/null; shield_off vm >/dev/null; echo "$SHIELD_SAID,${SHIELD_GIVEN[vm]:-0},$(shield_sum "$DN/ref")")" "error: not in the world,0,given=5000 host=0 vm=5000"
	t "shield: two of different size, each taken back whole" "$(dc() { echo "$1 $2" >> "$DN/two"; [ "$2" = actions ] && echo "hp=20000.0/20000.0" || echo ran; }; shield_on vm 300 >/dev/null; shield_on vm >/dev/null; shield_off vm; shield_off vm; shield_sum "$DN/two")" "given=5300 host=0 vm=0"
	t "shield: the first given taken back first, by its size" "$(dc() { echo "$1 $2" >> "$DN/size"; [ "$2" = actions ] && echo "hp=20000.0/20000.0" || echo ran; }; shield_on vm 300 >/dev/null; shield_on vm >/dev/null; shield_off vm 300; shield_off vm; shield_sum "$DN/size")" "given=5300 host=0 vm=0"
	t "shield: what a step left on is taken back after it, and said" "$(dc() { echo "$1 $2" >> "$DN/left"; [ "$2" = actions ] && echo "hp=20000.0/20000.0" || echo ran; }; say() { echo "$*"; }; shield_on vm 300 >/dev/null; shield_on vm >/dev/null; shield_on host >/dev/null; shields_settle npcs | grep -c 'npcs ended with'; shield_sum "$DN/left")" "2
given=10300 host=0 vm=0"
	# no step gives a player health of its own: what shield_on does not know of is never taken back
	t "shield: every health a step gives a player goes through shield_on" "$(grep -nE '^[^#]*player\.modav health' "$RIG"/steps/*.sh | grep -vE '\)\s+echo |\) echo|^[^:]*:[0-9]+:\s+(t|"rc=)' | cut -c1-200)" ""
	t "shield: shield_on is never called in a subshell" "$(grep -nE '^[^#]*[$][(]shield_on' "$RIG"/steps/*.sh)" ""
	DOWNED_UP='phase=up said=up secondsLeft=0 oursOn=1 essential=1 noRecovery=0 lifeState=0 downs=0'
	t "down_now: up is not" "$(down_now "$DOWNED_UP" || echo no)" no
	t "down_now: down" "$(down_now "${DOWNED_UP/phase=up/phase=down}" && echo yes)" yes
	t "down_now: bled out" "$(down_now "${DOWNED_UP/phase=up/phase=bledOut}" && echo yes)" yes
	t "down_now: getting up is not" "$(down_now "${DOWNED_UP/phase=up/phase=gettingUp}" || echo no)" no
	t "down_now: no reply is not" "$(down_now "" || echo no)" no
	# the watch, both ways: a run (a sleeping process) that the host's down stops, with the host's game closed first
	dw() {  # dw <phase after 2 reads>: what the watch did
		echo 0 > "$DN/n"; rm -f "$DN/flag" "$DN/flag.off" "$DN/closed"
		( DOWN_WATCH_EVERY=0; DW_PHASE=$1
		  dc() { local n; n=$(($(cat "$DN/n") + 1)); echo $n > "$DN/n"; [ $n -ge 3 ] && echo "phase=$DW_PHASE said=waiting" || echo "phase=up said=up"; }
		  down_close_host() { echo closed > "$DN/closed"; }
		  command sleep 30 & pid=$!
		  [ "$1" = up ] && ( command sleep 4; : > "$DN/flag.off" ) &
		  down_watch "$pid" "$DN/flag"; command sleep 0.2
		  if kill -0 "$pid" 2>/dev/null; then echo "run:alive"; kill "$pid"; else echo "run:stopped"; fi
		  echo "closed:$(cat "$DN/closed" 2>/dev/null || echo no) flag:$(cut -c1-10 "$DN/flag" 2>/dev/null || echo none)" ) 2>/dev/null | tr '\n' ' '
	}
	t "down_watch: the host's player down: its game closed, the run sent TERM" "$(dw down)" "run:stopped closed:closed flag:phase=down "
	t "down_watch: up all along: nothing done, ends with the restore's .off" "$(dw up)" "run:alive closed:no flag:none "
	t "down_stopped: a flag stops the run as rig broken" "$( (A_OUT=$d/ds; a_init ds >/dev/null; a_on_stop() { :; }; a_summary() { :; }; printf 'phase=down said=waiting\n' > "$DN/f2"; down_stopped "$DN/f2" >/dev/null && cut -f1,3 "$A_RESULTS") | tr '\t' ' ')" "FAIL run stopped: the host's player was downed"
	t "down_stopped: no flag, not stopped" "$(down_stopped "$DN/none" || echo no)" no
	t "guard_down: a player down stops the run" "$( (A_OUT=$d/gd; a_init gd >/dev/null; a_on_stop() { :; }; a_summary() { :; }; down_close_host() { :; }; dc() { [ "$1" = vm ] && echo "phase=down" || echo "phase=up"; }; guard_down x >/dev/null || echo stopped) )" stopped
	t "guard_down: both up, on" "$(dc() { echo "phase=up"; }; guard_down x && echo on)" on
	# the downed step's pause of the watch: only while it has not ended and the host's player is down with time left
	DP=$DN/pf; _now_s() { echo 1000; }
	DPD="${DOWNED_UP/phase=up/phase=down}"; DPD=${DPD/secondsLeft=0/secondsLeft=30}
	rm -f "$DP.pause"; t "down_paused: no pause, not paused" "$(down_paused "$DP" "$DPD" || echo no)" no
	echo "1060 downed" > "$DP.pause"; t "down_paused: a pause, down with 30 s left" "$(down_paused "$DP" "$DPD" && echo yes)" yes
	t "down_paused: ... 12 s left is the margin: acts" "$(down_paused "$DP" "${DPD/secondsLeft=30/secondsLeft=12}" || echo no)" no
	t "down_paused: ... bled out: acts" "$(down_paused "$DP" "${DPD/phase=down/phase=bledOut}" || echo no)" no
	t "down_paused: ... no time read: acts" "$(down_paused "$DP" "${DPD/secondsLeft=30/secondsLeft=x}" || echo no)" no
	echo "999 downed" > "$DP.pause"; t "down_paused: a pause that has ended: acts" "$(down_paused "$DP" "$DPD" || echo no)" no
	t "down_pause: no run (no DOWN_FLAG), nothing written" "$(rm -f "$DP.pause"; DOWN_FLAG=""; down_pause downed >/dev/null; [ -e "$DP.pause" ] && echo written || echo none)" none
	t "down_pause: its end, at most DOWN_PAUSE_MOST" "$(DOWN_FLAG=$DP; down_pause downed 900 >/dev/null; cat "$DP.pause")" "$((1000 + DOWN_PAUSE_MOST)) downed"
	t "down_pause: a shorter one as asked" "$(DOWN_FLAG=$DP; down_pause downed 40 >/dev/null; cat "$DP.pause")" "1040 downed"
	t "down_resume: the pause gone" "$(DOWN_FLAG=$DP; down_resume; [ -e "$DP.pause" ] && echo kept || echo gone)" gone
	# the watch, paused: a down with time left is let be; bled out stops the run all the same
	dwp() {  # dwp <phase after 2 reads> <secondsLeft>: what the paused watch did
		echo 0 > "$DN/n"; rm -f "$DN/flag" "$DN/flag.off" "$DN/closed"; echo "2000 downed" > "$DN/flag.pause"
		( DOWN_WATCH_EVERY=0; DW_PHASE=$1; DW_LEFT=$2
		  dc() { local n; n=$(($(cat "$DN/n") + 1)); echo $n > "$DN/n"; [ $n -ge 3 ] && echo "phase=$DW_PHASE said=waiting secondsLeft=$DW_LEFT" || echo "phase=up said=up secondsLeft=0"; }
		  down_close_host() { echo closed > "$DN/closed"; }
		  command sleep 30 & pid=$!
		  ( command sleep 4; : > "$DN/flag.off" ) &
		  down_watch "$pid" "$DN/flag"; command sleep 0.2
		  if kill -0 "$pid" 2>/dev/null; then echo "run:alive"; kill "$pid"; else echo "run:stopped"; fi
		  echo "closed:$(cat "$DN/closed" 2>/dev/null || echo no)" ) 2>/dev/null | tr '\n' ' '
	}
	t "down_watch, paused: the host down with time left is let be" "$(dwp down 30)" "run:alive closed:no "
	t "down_watch, paused: near its end it acts" "$(dwp down 5)" "run:stopped closed:closed "
	t "down_watch, paused: bled out it acts" "$(dwp bledOut 0)" "run:stopped closed:closed "
	rm -f "$DN/flag.pause"; unset -f _now_s; _now_s() { date +%s; }
	# the final's deaths: none meant, none allowed; the downed step's one, exactly that one
	fd() { ( A_OUT=$d/fd$1; a_init fd >/dev/null; A_OUT=$d/fd$1; pass "still running" ok >/dev/null; for ((i = 0; i < $2; i++)); do deaths_expected_add; done; final_vm_deaths "$3" >/dev/null; tail -n 1 "$A_RESULTS" | cut -f1 | tr '\n' ' ' ); }
	t "final: no death meant, none" "$(fd 1 0 0)" "PASS "
	t "final: no death meant, one" "$(fd 2 0 1)" "FAIL "
	t "final: the downed step's one, one" "$(fd 3 1 1)" "PASS "
	t "final: the downed step's one, two" "$(fd 4 1 2)" "FAIL "

	# path_to: pathto first, walkto with the time left after a pathto short of it; a fake player whose pathto ends as
	# PT_PATH says (arrived, stuck, refused: an older plugin, or never: still pathing at its time) and whose walkto as PT_PAD
	# says (arrived, stuck, refused). Each command is kept in order.
	PT=$d/pt
	pt_run() {
		mkdir -p "$PT"; : > "$PT/said"
		( PT_PATH=$1 PT_PAD=$2
		  say() { :; }
		  dc() {
			# A walkto gets the time left by $SECONDS: a loaded machine that lets a real second pass between the pathto and
			# it gives 19 for 20, which is right, so it is written as 20.
			if [[ $2 == "walkto "*" 19" ]]; then echo "${2% 19} 20"; else echo "$2"; fi >> "$PT/said"
			case "$2" in
				where) echo "$WHERE" ;;
				"pathto stop") SECONDS=$((SECONDS + 25)); echo "stopped; last: stopped (stop) to 0001A2B3 dist=900" ;;  # its time went by
				"pathto "*) [ "$PT_PATH" = refused ] && echo "error: unknown command 'pathto'" || echo "pathing to ${2#pathto } from (0,0), 900 away" ;;
				pathto) case "$PT_PATH" in
					arrived) echo "not walking; last: arrived to 0001A2B3 dist=60 closest=60 at=(1,2,3) after 4.0 s packages=1" ;;
					stuck) echo "not walking; last: stuck (moved 3 in 5 s) to 0001A2B3 dist=700 closest=650 at=(1,2,3) after 9.0 s packages=1" ;;
					*) echo "pathing to 0001A2B3 dist=800 closest=800 at=(1,2,3) after 1.0 s packages=1" ;;
				esac ;;
				"walkto "*) [ "$PT_PAD" = refused ] && echo "error: the game's XInput isn't hooked" || echo "walking to (1,2) from (0,0), 700 away, speed 0.60, radius 80" ;;
				walkto) [ "$PT_PAD" = arrived ] && echo "not walking; last: arrived to 0001A2B3 dist=70 closest=70 at=(5,6,7) after 3.0 s" ||
					echo "not walking; last: stuck to 0001A2B3 dist=600 closest=600 at=(5,6,7) after 8.0 s" ;;
			esac
		  }
		  rc=0; path_to host "$3" 0.6 80 "${4:-20}" || rc=$?
		  echo "$rc|$PATH_HOW|$(cut -c1-24 <<<"$PATH_END")|$(grep -v '^pathto$\|^walkto$' "$PT/said" | tr '\n' ';')" )
	}
	t "path_to: a pathto that arrives is all" "$(pt_run arrived arrived 0001A2B3)" "0|pathto|arrived to 0001A2B3 dist|pathto 0001A2B3 0.6 80 20;"
	t "path_to: a pathto stuck short: walkto on, and it arrives" "$(pt_run stuck arrived 0001A2B3)" "0|walkto|arrived to 0001A2B3 dist|pathto 0001A2B3 0.6 80 20;where;downed;walkto 0001A2B3 0.6 80 20;"
	t "path_to: both short: 1, the walkto's end said" "$(pt_run stuck stuck 0001A2B3)" "1|walkto|stuck to 0001A2B3 dist=6|pathto 0001A2B3 0.6 80 20;where;downed;walkto 0001A2B3 0.6 80 20;where;downed;"
	t "path_to: a plugin without pathto: walkto alone" "$(pt_run refused arrived 0001A2B3)" "0|walkto|arrived to 0001A2B3 dist|pathto 0001A2B3 0.6 80 20;walkto 0001A2B3 0.6 80 20;"
	t "path_to: neither starts: 2, both replies said" "$(pt_run refused refused 0001A2B3 | cut -d'|' -f1,2,3)" "2||pathto replied 'error: u"
	t "path_to: a pathto short and no walkto: 1, the pathto's end stands" "$(pt_run stuck refused 0001A2B3 | cut -d'|' -f1-3)" "1|pathto|stuck (moved 3 in 5 s) t"
	t "path_to: a pathto past its time is stopped, then walkto for at least PATH_MIN_PAD s" "$(pt_run never arrived 0001A2B3 | cut -d'|' -f4)" "pathto 0001A2B3 0.6 80 20;pathto stop;walkto 0001A2B3 0.6 80 5;"
	t "path_to: a point x y z: pathto to it, walkto to its x y" "$(pt_run stuck arrived "100 -200 30" | cut -d'|' -f4)" "pathto 100 -200 30 0.6 80 20;where;downed;walkto 100 -200 0.6 80 20;"
	t "path_to: a point x y: z where the player stands" "$(pt_run arrived arrived "100 -200" | cut -d'|' -f4)" "where;pathto 100 -200 -128 0.6 80 20;"
	t "walk_up: six arguments under set -u (f17: radius=$7 unbound ended the run)" "$(VM_SSH=$VM_SSH bash -uc '. tools/rig/steps.sh >/dev/null 2>&1; d() { echo 10; }; walk_up vm 00000001 50 d 5 3 >/dev/null 2>&1; echo rc=$?' 2>&1 | tail -1)" "rc=0"
	t "env.sh: the dev channel's exec is braced, so its 2>/dev/null does not stay on for the run" "$(grep -cE '^[[:space:]]*if exec 3<>.* 2>/dev/null' tools/rig/env.sh)" 0

	# the bug report's check: the dev reply's file name, and the file read back (counts only, never what it found)
	t "report_name: the file of the dev reply" "$(report_name 'report=%USERPROFILE%\Documents\My Games\Skyrim Special Edition\SKSE\SkyrimCoop-report-2026-11-29_10-15-00.txt')" "SkyrimCoop-report-2026-11-29_10-15-00.txt"
	t "report_name: an error is none" "$(report_name 'error: no log folder')" ""
	RP=$d/report.txt
	printf 'SkyrimCoop 0.4.0 bug report, 2026-11-29 10:15:00 (asked for by the dev channel)\nIt holds:\n\n===== SkyrimCoop.log: this launch%ss plugin log =====\nat %%USERPROFILE%%\\Documents, player 2 ~3fa2c1\n' "'" > "$RP"
	n() { grep -c "^$1" <<<"$o"; }
	o=$(PRIVATE_PATTERNS=$d/none; report_judge "$RP" host Testuser TESTPC); t "report_judge: a clean report passes (no patterns file: a WARN)" "$(n PASS) $(n FAIL) $(n WARN)" "4 0 1"
	o=$(PRIVATE_PATTERNS=$d/none; report_judge "$RP" vm '%USERNAME%' user); t "report_judge: an unexpanded or common name is not looked for" "$(n FAIL)" 0
	echo 'C:\Users\testuser\x from TESTPC 76561190000000001' >> "$RP"
	o=$(PRIVATE_PATTERNS=$d/none; report_judge "$RP" host Testuser TESTPC); t "report_judge: a user name, a computer name and a Steam id fail" "$(n FAIL)" 2
	case "$o" in *estuser*|*TESTPC*|*76561190000000001*) echo "FAIL report_judge: printed what it found"; bad=1 ;; *) echo "ok   report_judge: counts only" ;; esac
	o=$(report_judge "$d/missing.txt" host); t "report_judge: no file fails" "$(n FAIL)" 1

	# the step list: every step has its function and its line
	for s in $STEPS; do
		declare -F "step_$s" >/dev/null || { echo "FAIL step $s has no step_$s"; bad=1; }
		[ -n "${STEP_INFO[$s]:-}" ] || { echo "FAIL step $s has no STEP_INFO line"; bad=1; }
	done
	echo "ok   every step has a function and a line"
	[ $bad -eq 0 ] && echo "steps.sh selftest: all ok" || echo "steps.sh selftest: FAILED"
	rm -rf "$d"; exit $bad
fi
