# questscan.ps1 [-Data <game Data folder>] [-Write [-Out <header>]] [-Audit] [-Owed] [-Handed] [-Order] [-Choices] [-Rewards] [-Items] [-Setters] [-Locks] [-Controls] [-Dump <editor ID>]
# Reads Skyrim Special Edition's own files (Skyrim.esm, Update.esm, Dawnguard.esm, HearthFires.esm, Dragonborn.esm and the
# scripts in Skyrim - Misc.bsa, then the loose ones in Data\Scripts; nothing is written there) and lists every stage of a
# quest a session may share (a journal type other than misc, or none and by what it does a story, and an editor ID) whose fragment moves the player, fades the
# screen out or takes their controls away, itself or through the scripts it calls and the stages it sets or the quests it
# starts (tools/questscan.cs, MoveScan), each with the chain it followed. With -Write: writes those stages as
# src/game/StageRows.h (or -Out), QuestRules::STAGE_RULES's rows (docs/DESIGN.md, "Stages that move the player"), with the
# containers scripts keep a player's things in beside it as StashRows.h (LootRules::STASHES) and the functions that change
# what the player is as CharacterCalls.h (KeepRules::CHARACTER_CALLS), and prints what it wrote. With -Dump <editor ID>: that quest's record and its stage fragments, disassembled (or, for an image space, whether it plays out or stays on). Windows PowerShell 5.1 compiles the reader (tools/questscan.cs) on the fly; the scan runs at idle
# priority and reads only the files' quest and image space records and the scripts' archive.
# With -Audit: writes every quest of the masters, judged as the game judges it (shared, shared with limits, not shared,
# with the reason), as src/game/QuestAudit.h (QuestRules::QUEST_AUDIT, which the code reads) and docs/QUEST-AUDIT.md, and
# prints the counts. With -Owed: every row's condition (when its effect cannot happen), and every word of power a row's
# fragment teaches and every quest it starts, each with whether a game that drops the stage owes it (STAGE_OWED) or why
# not. With -Handed: every thing an object's own script gives from an alias of its quest, and which of them a later quest
# needs (HANDED_THINGS, written by -Write as HandedRows.h). With -Order: every quest a session may share whose stage fragment sets a lower stage of its own
# quest (the rules take a higher stage for a later one), and those whose record lets a stage be set again. With -Choices:
# every quest a session may share whose script property a dialogue line's or a scene's fragment writes (those run only
# in one game) and whether the quest reads it again, and the globals such fragments set. With -Rewards: every topic info
# of a quest a session may share whose own fragment gives the player an item (AddItem from nothing, or handed over), judged
# as the plugin judges it (reward, a stage's, a key), with its topic, speaker, conditions, the topics that lead to it and where
# its speaker is placed (tools/rig/steps/rewards.sh takes its quest
# from it). With -Items: everything a script gives our player or takes from them, a stage's fragment by its stage (ROW: a
# stage held for a far friend, OWN: each player's own), then the scripts of objects, scenes and talks. With -Setters: every
# stage of every quest a session may share, and what sets it ("nothing found": only the console, or a number the scan can't
# read), which tells a real step from a jump ahead for testing (-Owed asks it for the items a stage left out owes).
# With -Locks: every script function that locks a door for good, or blocks its use, with the doors out of that door's cell: ALL (each
# way out is locked, by it or by its record), some, within (a door inside the cell: which part it shuts off is not told), outside.
# A stage's fragment runs in every game of a session, also in that of a player still behind the door (src/game/ShutInRules.h).
# With -Controls: every script function that is no stage's fragment and takes our player's controls (a trigger, a sleep, a talk), what
# it takes, and whether that script gives them back itself (src/game/ControlsRule.h).
param([string]$Data = 'F:\SteamLibrary\steamapps\common\Skyrim Special Edition\Data', [switch]$Write, [switch]$Audit, [switch]$Owed, [switch]$Handed, [switch]$Order, [switch]$Choices, [switch]$Rewards, [switch]$Items, [switch]$Setters, [switch]$Locks, [switch]$Controls, [string]$Dump,
	[string]$Out = (Join-Path $PSScriptRoot '..\src\game\StageRows.h'))
$ErrorActionPreference = 'Stop'
[System.Diagnostics.Process]::GetCurrentProcess().PriorityClass = 'Idle'
Add-Type -TypeDefinition (Get-Content -Raw (Join-Path $PSScriptRoot 'questscan.cs')) -ReferencedAssemblies System.Core -Language CSharp
if ($Dump) { [MoveScan]::Dump($Data, $Dump); return }
if ($Owed) { [MoveScan]::Owed($Data); return }
if ($Handed) { [MoveScan]::Handed($Data); return }
if ($Order) { [MoveScan]::Order($Data); return }
if ($Choices) { [MoveScan]::Choices($Data); return }
if ($Setters) { [MoveScan]::Setters($Data); return }
if ($Controls) { [MoveScan]::Controls($Data); return }
if ($Locks) { [MoveScan]::Locks($Data); return }
if ($Items) { [MoveScan]::Items($Data); return }
if ($Rewards) { [MoveScan]::Rewards($Data); return }
if ($Audit) {
	$all = [MoveScan]::Audit($Data)
	[IO.File]::WriteAllText([IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\src\game\QuestAudit.h')), [MoveScan]::AuditHeader($all))
	[IO.File]::WriteAllText([IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\docs\QUEST-AUDIT.md')), [MoveScan]::AuditDoc($all))
	$all | Group-Object Verdict, Why | Sort-Object Name | ForEach-Object { '{0,-24} {1}' -f $_.Name, $_.Count }
	return
}
if ($Write) {
	$header = [MoveScan]::Header($Data)
	[IO.File]::WriteAllText([IO.Path]::GetFullPath($Out), $header)  # ASCII, LF
	[IO.File]::WriteAllText([IO.Path]::GetFullPath((Join-Path (Split-Path $Out) 'StashRows.h')), [MoveScan]::StashHeader($Data))
	[IO.File]::WriteAllText([IO.Path]::GetFullPath((Join-Path (Split-Path $Out) 'CharacterCalls.h')), [MoveScan]::CharacterHeader($Data))
	[IO.File]::WriteAllText([IO.Path]::GetFullPath((Join-Path (Split-Path $Out) 'HandedRows.h')), [MoveScan]::HandedHeader($Data))
}
[MoveScan]::Run($Data)
