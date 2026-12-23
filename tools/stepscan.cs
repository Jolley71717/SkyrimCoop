using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;

// What a friend's quest step can do on our screen and around us, made here by the same stage (tools/stepscan.ps1): a menu
// it opens, a faction it turns hostile, a fight it starts, a crime it lays on our player. It walks the stages as
// tools/questscan.cs does (MoveScan.Walk) with what it looks for in place of a move, one walk for each kind, so that one
// find does not hide another.
public static class StepScan
{
    public class Mesg { public string Edid = ""; public bool Box; public int Buttons; }

    static readonly Dictionary<uint, Mesg> mesgs = new Dictionary<uint, Mesg>();
    static readonly Dictionary<string, Mesg> mesgByEdid = new Dictionary<string, Mesg>(StringComparer.OrdinalIgnoreCase);

    static bool Is(string a, string b) { return string.Equals(a, b, StringComparison.OrdinalIgnoreCase); }
    static string Bare(string a) { var n = a.Replace("::", ""); return n.EndsWith("_var", StringComparison.OrdinalIgnoreCase) ? n.Substring(0, n.Length - 4) : n; }

    static string TypeOf(SkyrimFiles.Func f, string a_var)
    {
        if (Is(a_var, "self")) return f.Obj;
        string t;
        if (f.Types.TryGetValue(a_var, out t)) return t;
        Game.Script s;
        for (var o = f.Obj; !string.IsNullOrEmpty(o) && Game.scripts.TryGetValue(o, out s); o = s.Obj.Parent)
            if (s.Obj.Types.TryGetValue(a_var, out t) || s.Obj.Types.TryGetValue(Bare(a_var), out t)) return t;
        return null;
    }

    // Each variable's source, where the code gives it: a property's name, the player, what it was cast from.
    static Dictionary<string, string> Sources(List<SkyrimFiles.Instr> a_code)
    {
        var from = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var i in a_code)
        {
            string to = null, src = null;
            if (i.Op == SkyrimFiles.CALLSTATIC && Is(i.Args[1], "GetPlayer")) { to = i.Args[2]; src = "player"; }
            else if (i.Op == SkyrimFiles.ASSIGN || i.Op == SkyrimFiles.CAST) { to = i.Args[0]; src = from.ContainsKey(i.Args[1]) ? from[i.Args[1]] : Bare(i.Args[1]); }
            else if (i.Op == SkyrimFiles.CALLMETHOD && i.Args[0].StartsWith("Get", StringComparison.OrdinalIgnoreCase)) { to = i.Args[2]; src = from.ContainsKey(i.Args[1]) ? from[i.Args[1]] : Bare(i.Args[1]); }
            else if (i.Op == 28) { to = i.Args[2]; src = i.Args[0]; }  // propget
            if (to != null && !Is(to, "::nonevar") && !from.ContainsKey(to)) from[to] = src;
        }
        return from;
    }

    static Mesg MesgOf(string a_name, SkyrimFiles.Quest a_quest)
    {
        uint form; Mesg m;
        if (a_quest != null && a_quest.Forms.TryGetValue(a_name, out form)) return mesgs.TryGetValue(form, out m) ? m : null;
        return mesgByEdid.TryGetValue(a_name, out m) ? m : null;
    }

    public delegate string Look(SkyrimFiles.Instr i, SkyrimFiles.Func f, SkyrimFiles.Quest q, Func<string, string> src);

    static string Arg(SkyrimFiles.Instr i, int n, Func<string, string> src) { return i.Args.Count > n ? src(i.Args[n]) : "?"; }

    static string Menu(SkyrimFiles.Instr i, SkyrimFiles.Func f, SkyrimFiles.Quest q, Func<string, string> src)
    {
        if (i.Op == SkyrimFiles.CALLSTATIC)
        {
            if (Is(i.Args[0], "debug") && Is(i.Args[1], "MessageBox")) return "Debug.MessageBox";
            if (Is(i.Args[0], "game") && (Is(i.Args[1], "ShowRaceMenu") || Is(i.Args[1], "ShowLimitedRaceMenu") || Is(i.Args[1], "ShowTrainingMenu"))) return "Game." + i.Args[1];
            return null;
        }
        if (i.Op != SkyrimFiles.CALLMETHOD) return null;
        if (Is(i.Args[0], "ShowGiftMenu") || Is(i.Args[0], "ShowBarterMenu") || Is(i.Args[0], "OpenInventory")) return i.Args[0] + " of " + src(i.Args[1]);
        if (Is(i.Args[0], "Show") && Is(TypeOf(f, i.Args[1]) ?? "", "Message"))
        {
            var m = MesgOf(src(i.Args[1]), q);
            if (m == null) return "Message.Show " + src(i.Args[1]) + " (record not known)";
            return m.Box ? "Message.Show " + m.Edid + " (box, " + m.Buttons + " buttons)" : null;
        }
        return null;
    }

    static string Faction(SkyrimFiles.Instr i, SkyrimFiles.Func f, SkyrimFiles.Quest q, Func<string, string> src)
    {
        if (i.Op != SkyrimFiles.CALLMETHOD) return null;
        var n = i.Args[0];
        if (Is(n, "SetEnemy") && !(i.Args.Count > 5 && Is(i.Args[4], "True") && Is(i.Args[5], "True"))) return "SetEnemy " + src(i.Args[1]) + ", " + Arg(i, 3, src);
        if (Is(n, "SetReaction") && !(i.Args.Count > 4 && (Is(i.Args[4], "0") || Is(i.Args[4], "2") || Is(i.Args[4], "3")))) return "SetReaction " + src(i.Args[1]) + ", " + Arg(i, 3, src) + ", " + Arg(i, 4, src);
        if (Is(n, "SetPlayerEnemy") && !(i.Args.Count > 3 && Is(i.Args[3], "False"))) return "SetPlayerEnemy " + src(i.Args[1]);
        return null;
    }

    static string Fight(SkyrimFiles.Instr i, SkyrimFiles.Func f, SkyrimFiles.Quest q, Func<string, string> src)
    {
        if (i.Op != SkyrimFiles.CALLMETHOD) return null;
        var n = i.Args[0];
        if (Is(n, "StartCombat") && Bare(Arg(i, 3, src)).ToLowerInvariant().Contains("player")) return "StartCombat " + src(i.Args[1]) + " on the player";
        if ((Is(n, "SetActorValue") || Is(n, "SetAV") || Is(n, "ForceActorValue") || Is(n, "ForceAV")) && i.Args.Count > 4 && Is(i.Args[3].Trim('"'), "Aggression") && !i.Args[4].StartsWith("0")) return n + " " + src(i.Args[1]) + " Aggression " + i.Args[4];
        return null;
    }

    static string PlayerFaction(SkyrimFiles.Instr i, SkyrimFiles.Func f, SkyrimFiles.Quest q, Func<string, string> src)
    {
        if (i.Op != SkyrimFiles.CALLMETHOD) return null;
        var n = i.Args[0];
        var who = src(i.Args[1]).ToLowerInvariant();
        bool player = who == "player" || who.EndsWith("playerref") || who.EndsWith("alias_player");
        if (player && (Is(n, "AddToFaction") || Is(n, "RemoveFromFaction") || Is(n, "SetFactionRank"))) return n + " player " + Arg(i, 3, src);
        return null;
    }

    static string Crime(SkyrimFiles.Instr i, SkyrimFiles.Func f, SkyrimFiles.Quest q, Func<string, string> src)
    {
        if (i.Op != SkyrimFiles.CALLMETHOD) return null;
        var n = i.Args[0];
        if (Is(n, "ModCrimeGold") || (Is(n, "SetCrimeGold") || Is(n, "SetCrimeGoldViolent")) && !(i.Args.Count > 3 && Is(i.Args[3], "0")) || Is(n, "SendAssaultAlarm") || Is(n, "SendPlayerToJail") ||
            Is(n, "SetPlayerExpelled") && !(i.Args.Count > 3 && Is(i.Args[3], "False"))) return n + " " + src(i.Args[1]) + " " + Arg(i, 3, src);
        return null;
    }

    static void Kind(string a_name, Look a_look, StringBuilder sb)
    {
        var walk = new MoveScan.Walk
        {
            Direct = (code, f, q) =>
            {
                var from = Sources(code);
                Func<string, string> src = v => from.ContainsKey(v) ? from[v] : Bare(v);
                var all = code.Select(i => a_look(i, f, q, src)).Where(w => w != null).Distinct().ToArray();
                return all.Length == 0 ? null : string.Join("; ", all);
            }
        };
        int stages = 0, scanned = 0, direct = 0;
        var quests = new HashSet<string>();
        var ends = new Dictionary<string, int>();
        var lines = new List<string>();
        foreach (var q in Game.quests.Values.Where(Game.Typed).OrderBy(x => x.Edid, StringComparer.OrdinalIgnoreCase))
            foreach (var st in q.Stages.Select(s => s.Index).Concat(q.Fragments.Keys).Distinct().OrderBy(x => x))
            {
                ++scanned;
                var why = walk.Stage(q, st);
                if (why == null) continue;
                ++stages;
                quests.Add(q.Edid);
                if (!why.Contains(" -> ")) ++direct;
                lines.Add(string.Format("{0} {1} {2}{3}  {4}", a_name, q.Edid, st, Game.Radiant(q) ? " (radiant)" : "", why));
            }
        foreach (var l in lines) sb.AppendLine(l);
        sb.AppendLine(string.Format("# {0}: {1} stages ({2} in the stage's own fragment) of {3} quests, of {4} stages of quests a session may share", a_name, stages, direct, quests.Count, scanned));
    }

    public static string Run(string a_data)
    {
        Game.Load(a_data);
        for (int file = 0; file < SkyrimFiles.MASTERS.Length; file++)
        {
            var path = Path.Combine(a_data, SkyrimFiles.MASTERS[file]);
            if (!File.Exists(path)) continue;
            SkyrimFiles.Records(path, file, "MESG", (id, body, at, size, global) =>
            {
                var m = new Mesg();
                for (int s = at, se = at + size; s < se;)
                {
                    string st = Encoding.ASCII.GetString(body, s, 4);
                    int ss = BitConverter.ToUInt16(body, s + 4), d = s + 6;
                    if (st == "EDID") m.Edid = Encoding.ASCII.GetString(body, d, Math.Max(0, ss - 1));
                    else if (st == "DNAM") m.Box = (BitConverter.ToUInt32(body, d) & 1) != 0;
                    else if (st == "ITXT") ++m.Buttons;
                    s = d + ss;
                }
                mesgs[id] = m;
            });
        }
        foreach (var m in mesgs.Values) mesgByEdid[m.Edid] = m;
        var sb = new StringBuilder();
        Kind("menu", Menu, sb);
        Kind("faction", Faction, sb);
        Kind("player-faction", PlayerFaction, sb);
        Kind("fight", Fight, sb);
        Kind("crime", Crime, sb);
        sb.AppendLine(string.Format("# message records {0}, {1} of them boxes", mesgs.Count, mesgs.Values.Count(m => m.Box)));
        return sb.ToString();
    }
}
