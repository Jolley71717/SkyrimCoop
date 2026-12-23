using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;

// What the trigger areas of the game's own files do to whoever walks in (docs/DESIGN.md, "Trigger areas"), read the way the
// plugin reads it as it runs (src/game/TriggerScripts.h, which this follows step by step): the compiled scripts of every
// placed reference that answers OnTriggerEnter. tools/triggerscan.ps1 runs it; nothing is written into the game's folder.
// Compiled together with questscan.cs, whose readers it uses, by Windows PowerShell 5.1's compiler (C# 5).
public static class TriggerScan
{
    [Flags]
    public enum Does { Nothing = 0, World = 1, Scene = 2, Player = 4, Leave = 8, Chance = 16, Story = 32, Spawns = 64, Weather = 128, Unread = 256, Stage = 512 }

    public class Facts
    {
        public Does Bits; public Dictionary<Does, string> Why = new Dictionary<Does, string>();
        public void Add(Does a_bit, string a_why) { if ((Bits & a_bit) == 0) Why[a_bit] = a_why; Bits |= a_bit; }
    }

    // ---- the scripts, every state's version of each function ----

    public class Script { public string Name; public string Parent = ""; public Dictionary<string, string> Types = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase); public Dictionary<string, List<SkyrimFiles.Func>> Funcs = new Dictionary<string, List<SkyrimFiles.Func>>(StringComparer.OrdinalIgnoreCase); }
    public static readonly Dictionary<string, Script> scripts = new Dictionary<string, Script>(StringComparer.OrdinalIgnoreCase);

    static void Add(byte[] a_pex)
    {
        List<SkyrimFiles.Obj> objs; List<SkyrimFiles.Func> funcs;
        try { funcs = SkyrimFiles.Pex(a_pex, out objs); } catch (Exception) { return; }
        foreach (var o in objs) { var s = new Script { Name = o.Name, Parent = o.Parent }; foreach (var t in o.Types) s.Types[t.Key] = t.Value; scripts[o.Name] = s; }
        foreach (var f in funcs)
        {
            Script s; List<SkyrimFiles.Func> l;
            if (!scripts.TryGetValue(f.Obj, out s)) continue;
            if (!s.Funcs.TryGetValue(f.Name, out l)) s.Funcs[f.Name] = l = new List<SkyrimFiles.Func>();
            l.Add(f);
        }
    }

    static bool Is(string a, string b) { return a.Equals(b, StringComparison.OrdinalIgnoreCase); }

    // A type's versions of a function: its own, else the nearest type's it extends.
    static List<SkyrimFiles.Func> Find(string a_type, string a_name)
    {
        Script s; List<SkyrimFiles.Func> l;
        for (int d = 0; d < 16 && !string.IsNullOrEmpty(a_type) && scripts.TryGetValue(a_type, out s); d++, a_type = s.Parent)
            if (s.Funcs.TryGetValue(a_name, out l)) return l;
        return null;
    }
    // Whether a type answers an event: a version of it that has code (the game's own ObjectReference declares every event, empty).
    public static bool Answers(string a_type, string a_event)
    {
        Script s; List<SkyrimFiles.Func> l;
        for (int d = 0; d < 16 && !string.IsNullOrEmpty(a_type) && scripts.TryGetValue(a_type, out s); d++, a_type = s.Parent)
            if (s.Funcs.TryGetValue(a_event, out l) && l.Any(f => f.Code.Count > 0)) return true;
        return false;
    }

    // ---- the walk ----

    const int PROPGET = 28, PROPSET = 29;  // SkyrimFiles.OPS
    static readonly string[] READS = { "get", "is", "has", "can", "would", "query", "count", "find", "wait", "registerfor", "unregisterfor" };
    static readonly HashSet<string> QUIET = new HashSet<string>(StringComparer.OrdinalIgnoreCase) { "gotostate", "onbeginstate", "onendstate", "play", "playandwait", "stop", "stopinstance", "trace", "log", "startobjectprofiling", "stopobjectprofiling", "setinstancevolume", "openuserlog", "closeuserlog", "traceuser", "tracestack", "traceconditional", "ramprumble" };
    static readonly HashSet<string> STAGES = new HashSet<string>(StringComparer.OrdinalIgnoreCase) { "setcurrentstageid", "setstage", "start", "stop", "reset", "completequest", "setobjectivecompleted", "setobjectivedisplayed", "setobjectivefailed", "completeallobjectives", "failallobjectives", "setactive" };
    static bool Quest(string a_type) { Script s; for (int d = 0; d < 16 && !string.IsNullOrEmpty(a_type); d++) { if (Is(a_type, "quest")) return true; a_type = scripts.TryGetValue(a_type, out s) ? s.Parent : ""; } return false; }
    static bool Reads(string a_name) { return READS.Any(p => a_name.StartsWith(p, StringComparison.OrdinalIgnoreCase)); }

    class Walk
    {
        public Facts Out = new Facts();
        readonly HashSet<string> seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        static string TypeOf(SkyrimFiles.Func f, string a_var)
        {
            if (Is(a_var, "self")) return f.Obj;
            string t; Script s;
            if (f.Types.TryGetValue(a_var, out t)) return t;
            for (var o = f.Obj; !string.IsNullOrEmpty(o) && scripts.TryGetValue(o, out s); o = s.Parent) if (s.Types.TryGetValue(a_var, out t)) return t;
            return "";
        }

        public void Call(string a_self, string a_type, string a_name, List<bool> a_player, int a_depth)
        {
            var versions = Find(a_type, a_name);
            if (versions == null || a_depth > 6) return;
            if (!seen.Add(a_type + "." + a_name + ":" + string.Join("", a_player.Select(p => p ? "1" : "0").ToArray()))) return;
            foreach (var f in versions) Run(a_self, f, a_player, a_depth);
        }

        void Run(string a_self, SkyrimFiles.Func f, List<bool> a_player, int a_depth)
        {
            var ours = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            for (int i = 0; i < f.Params.Count && i < a_player.Count; i++) if (a_player[i]) ours.Add(f.Params[i]);
            Func<string, bool> player = v => ours.Contains(v) || Named(v);
            Action<string, bool> set = (v, on) => { if (on) ours.Add(v); else ours.Remove(v); };
            var at = f.Obj + "." + f.Name + ": ";
            foreach (var i in f.Code)
            {
                var a = i.Args;
                if (i.Op == SkyrimFiles.ASSIGN) set(a[0], player(a[1]));
                else if (i.Op == SkyrimFiles.CAST) set(a[0], player(a[1]) && !Is(TypeOf(f, a[0]), "bool") && !Is(TypeOf(f, a[0]), "string"));
                else if (i.Op == PROPGET) set(a[2], false);
                else if (i.Op == PROPSET) { if (!Is(a[1], "self")) Out.Add(Does.World, at + "sets " + a[0]); }
                else if (i.Op == SkyrimFiles.CALLMETHOD || i.Op == SkyrimFiles.CALLPARENT)
                {
                    bool method = i.Op == SkyrimFiles.CALLMETHOD;
                    var name = a[0]; var on = method ? a[1] : "self"; var dst = method ? a[2] : a[1];
                    var args = a.Skip(method ? 3 : 2).ToList();
                    var flags = args.Select(player).ToList();
                    Script s;
                    var type = method ? (Is(on, "self") ? a_self : TypeOf(f, on)) : (scripts.TryGetValue(f.Obj, out s) ? s.Parent : "");
                    set(dst, false);
                    var body = Find(type, name);
                    bool coded = body != null && body.Any(v => v.Code.Count > 0);
                    if (player(on)) { if (!Reads(name) && !QUIET.Contains(name)) Out.Add(Does.Player, at + type + "." + name); }
                    else if (coded) Call(Is(on, "self") || !method ? a_self : type, type, name, flags, a_depth + 1);
                    else Native(at, type, name, on, flags);
                    if (Is(name, "RegisterForSingleUpdate") || Is(name, "RegisterForUpdate")) Call(a_self, a_self, "OnUpdate", new List<bool>(), a_depth + 1);
                }
                else if (i.Op == SkyrimFiles.CALLSTATIC)
                {
                    var type = a[0]; var name = a[1]; var flags = a.Skip(3).Select(player).ToList();
                    var body = Find(type, name);
                    set(a[2], Is(type, "game") && Is(name, "getplayer"));
                    if (body != null && body.Any(v => v.Code.Count > 0)) Call(type, type, name, flags, a_depth + 1);
                    else Static(at, type, name);
                }
                else if (i.Op >= 1 && i.Op <= 19 || i.Op == 27 || i.Op == 30 || i.Op == 31 || i.Op == 32) set(a[0], false);
            }
        }

        // A variable named for the player holds them, whatever the record puts in it.
        static bool Named(string a_var)
        {
            var n = a_var.Replace("::", ""); if (n.EndsWith("_var", StringComparison.OrdinalIgnoreCase)) n = n.Substring(0, n.Length - 4);
            return Is(n, "player") || Is(n, "playerref") || Is(n, "playeractor") || Is(n, "playerreference");
        }

        void Native(string a_at, string a_type, string a_name, string a_on, List<bool> a_flags)
        {
            var what = a_at + a_type + "." + a_name;
            bool given = a_flags.Any(x => x);
            if (Is(a_type, "ImageSpaceModifier") || Is(a_type, "MusicType") || Is(a_type, "Message")) { Out.Add(Does.Player, what); return; }
            if (Is(a_type, "Weather")) { Out.Add(Does.Weather, what); return; }
            if (a_name.StartsWith("SendStoryEvent", StringComparison.OrdinalIgnoreCase)) { Out.Add(Does.Story, what); return; }
            if (given && (Is(a_type, "Spell") || Is(a_type, "Scroll") || Is(a_type, "VisualEffect") || Is(a_type, "EffectShader") || Is(a_type, "Topic"))) { Out.Add(Does.Player, what); return; }
            if (given && (Is(a_name, "Activate") || Is(a_name, "SetActorCause") || Is(a_name, "ForceRefTo") || Is(a_name, "MoveTo"))) { Out.Add(Does.Player, what); return; }
            if (Reads(a_name) || QUIET.Contains(a_name)) return;
            if (STAGES.Contains(a_name) && Quest(a_type)) { Out.Add(Does.Stage, what); return; }
            if (Is(a_type, "Scene") && (Is(a_name, "Start") || Is(a_name, "ForceStart"))) { Out.Add(Does.Scene, what); Out.Add(Does.World, what); return; }
            if (a_name.StartsWith("PlaceAtMe", StringComparison.OrdinalIgnoreCase) || a_name.StartsWith("PlaceActorAtMe", StringComparison.OrdinalIgnoreCase)) Out.Add(Does.Spawns, what);
            if (Is(a_on, "self") && (a_name.StartsWith("Disable", StringComparison.OrdinalIgnoreCase) || Is(a_name, "Delete"))) return;  // its own end
            Out.Add(Does.World, what);
        }

        void Static(string a_at, string a_type, string a_name)
        {
            var what = a_at + a_type + "." + a_name;
            if (Is(a_type, "Utility")) { if (a_name.StartsWith("Random", StringComparison.OrdinalIgnoreCase)) Out.Add(Does.Chance, what); return; }
            if (Is(a_type, "Math") || QUIET.Contains(a_name) || a_name.StartsWith("Shake", StringComparison.OrdinalIgnoreCase) || a_name.StartsWith("Get", StringComparison.OrdinalIgnoreCase) || a_name.StartsWith("Is", StringComparison.OrdinalIgnoreCase) || a_name.StartsWith("Query", StringComparison.OrdinalIgnoreCase) || a_name.StartsWith("Find", StringComparison.OrdinalIgnoreCase)) return;
            if (Is(a_type, "Weather")) { Out.Add(Does.Weather, what); return; }
            Out.Add(Does.Player, what);  // Game's and Debug's others: the player's screen, controls, saves, words, achievements
        }
    }

    static readonly Dictionary<string, Facts> known = new Dictionary<string, Facts>(StringComparer.OrdinalIgnoreCase);
    public static Facts Of(string a_type)
    {
        Facts f;
        if (known.TryGetValue(a_type, out f)) return f;
        var w = new Walk();
        w.Call(a_type, a_type, "OnTriggerEnter", new List<bool> { true }, 0);
        if (Answers(a_type, "OnTriggerLeave")) w.Out.Add(Does.Leave, a_type + ": OnTriggerLeave");
        if (Answers(a_type, "OnTrigger")) w.Out.Add(Does.Leave, a_type + ": OnTrigger");
        return known[a_type] = w.Out;
    }

    // As TriggerScripts::Judge.
    public static string Verdict(Does a_bits)
    {
        if ((a_bits & Does.Unread) != 0) return "unread";
        if ((a_bits & Does.Player) != 0) return "player";
        if ((a_bits & Does.Leave) != 0) return "leave";
        if ((a_bits & Does.Story) != 0) return "story";
        if ((a_bits & Does.Weather) != 0) return "weather";
        if ((a_bits & Does.Chance) != 0) return "chance";
        if ((a_bits & Does.World) == 0) return (a_bits & Does.Stage) != 0 ? "quest" : "nothing";
        return "shared";
    }

    // ---- the placed references ----

    public class Ref { public uint Id; public uint Base; public string Cell = ""; public List<string> Scripts = new List<string>(); }
    public static readonly Dictionary<uint, Ref> refs = new Dictionary<uint, Ref>();
    static readonly Dictionary<uint, List<string>> bases = new Dictionary<uint, List<string>>();

    static ushort U16(byte[] b, ref int p) { var v = BitConverter.ToUInt16(b, p); p += 2; return v; }
    static string W(byte[] b, ref int p) { int n = U16(b, ref p); var s = Encoding.ASCII.GetString(b, p, n); p += n; return s; }
    static List<string> ScriptNames(byte[] b, int p)
    {
        var into = new List<string>();
        int ver = U16(b, ref p); U16(b, ref p); int n = U16(b, ref p);
        for (int i = 0; i < n; i++)
        {
            into.Add(W(b, ref p)); if (ver >= 4) p++;
            int props = U16(b, ref p);
            for (int k = 0; k < props; k++)
            {
                W(b, ref p); int t = b[p++]; if (ver >= 4) p++;
                if (t == 1) p += 8; else if (t == 2) W(b, ref p); else if (t == 3 || t == 4) p += 4; else if (t == 5) p++;
                else { int c = BitConverter.ToInt32(b, p); p += 4; for (int q = 0; q < c; q++) { if (t == 11) p += 8; else if (t == 12) W(b, ref p); else if (t == 15) p++; else p += 4; } }
            }
        }
        return into;
    }

    static void Read(byte[] a_body, int a_at, int a_size, Func<uint, uint> a_global, out string a_edid, out uint a_base, out List<string> a_scripts)
    {
        a_edid = ""; a_base = 0; a_scripts = null; int big = -1;
        for (int s = a_at; s + 6 <= a_at + a_size;)
        {
            var st = Encoding.ASCII.GetString(a_body, s, 4); int ss = BitConverter.ToUInt16(a_body, s + 4);
            if (big >= 0) { ss = big; big = -1; }
            if (st == "XXXX") { big = (int)BitConverter.ToUInt32(a_body, s + 6); s += 10; continue; }
            if (st == "EDID") a_edid = Encoding.ASCII.GetString(a_body, s + 6, Math.Max(0, ss - 1));
            else if (st == "NAME" && ss == 4) a_base = a_global(BitConverter.ToUInt32(a_body, s + 6));
            else if (st == "VMAD") a_scripts = ScriptNames(a_body, s + 6);
            s += 6 + ss;
        }
    }

    public static void Load(string a_data, string[] a_plugins)
    {
        if (a_plugins != null && a_plugins.Length > 0) SkyrimFiles.MASTERS = a_plugins;
        var packed = new List<string>();
        foreach (var archive in new[] { SkyrimFiles.SCRIPTS }.Concat(SkyrimFiles.MASTERS.Select(m => Path.GetFileNameWithoutExtension(m) + ".bsa")).Where(n => File.Exists(Path.Combine(a_data, n))))
            foreach (var kv in SkyrimFiles.Bsa(Path.Combine(a_data, archive), n => n.EndsWith(".pex", StringComparison.OrdinalIgnoreCase), packed)) Add(kv.Value);
        if (packed.Count > 0) Console.WriteLine("# compressed scripts not read: " + packed.Count);
        for (int f = 0; f < SkyrimFiles.MASTERS.Length; f++)
        {
            var path = Path.Combine(a_data, SkyrimFiles.MASTERS[f]);
            if (!File.Exists(path)) { Console.WriteLine("# not installed: " + SkyrimFiles.MASTERS[f]); continue; }
            SkyrimFiles.Records(path, f, "ACTI", (id, body, at, size, g) => { string e; uint b; List<string> s; Read(body, at, size, g, out e, out b, out s); if (s != null) bases[id] = s; else bases.Remove(id); });
            foreach (var group in new[] { "CELL", "WRLD" })
            {
                string cell = "", world = "";
                SkyrimFiles.Group(path, f, group, (type, id, body, at, size, g) =>
                {
                    if (type != "REFR" && type != "CELL" && type != "WRLD") return;
                    string e; uint b; List<string> s, more;
                    Read(body, at, size, g, out e, out b, out s);
                    if (type == "WRLD") { world = e; return; }
                    if (type == "CELL") { cell = e.Length > 0 ? e : world; return; }
                    var all = s ?? new List<string>();
                    if (bases.TryGetValue(b, out more)) all = all.Concat(more).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
                    if (all.Any(x => Answers(x, "OnTriggerEnter"))) refs[id] = new Ref { Id = id, Base = b, Cell = cell, Scripts = all };
                });
            }
        }
    }

    // One line a script: its verdict, how many placed references carry it, why.
    public static string Report()
    {
        var count = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        foreach (var r in refs.Values) foreach (var s in r.Scripts) if (Answers(s, "OnTriggerEnter")) { int n; count.TryGetValue(s, out n); count[s] = n + 1; }
        var sb = new StringBuilder();
        var byVerdict = count.GroupBy(k => Verdict(Of(k.Key).Bits)).OrderBy(g => g.Key);
        foreach (var g in byVerdict) sb.Append(string.Format("# {0}: {1} scripts on {2} references\n", g.Key, g.Count(), g.Sum(k => k.Value)));
        foreach (var kv in count.OrderBy(k => Verdict(Of(k.Key).Bits)).ThenByDescending(k => k.Value).ThenBy(k => k.Key, StringComparer.OrdinalIgnoreCase))
        {
            var f = Of(kv.Key);
            sb.Append(string.Format("{0}\t{1}\t{2}\t{3}\n", Verdict(f.Bits), kv.Value, kv.Key, string.Join("; ", f.Why.Select(w => w.Key + "=" + w.Value).ToArray())));
        }
        return sb.ToString();
    }
}
