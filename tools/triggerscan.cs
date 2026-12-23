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

    const int PROPGET = 28, PROPSET = 29, RETURN = 26, ARRAYGET = 32, ARRAYSET = 33;  // SkyrimFiles.OPS
    // What a variable holds, as far as the code tells: the greater wins where two ways meet.
    public enum Holds { Other, Unknown, Player }
    static HashSet<string> Names(params string[] a_names) { return new HashSet<string>(a_names, StringComparer.OrdinalIgnoreCase); }
    static readonly string[] READS = { "get", "is", "has", "can", "would", "query", "count", "find", "wait", "registerfor", "unregisterfor" };
    static readonly HashSet<string> QUIET = Names("gotostate", "onbeginstate", "onendstate", "play", "playandwait", "stop", "stopinstance", "trace", "log", "startobjectprofiling", "stopobjectprofiling", "setinstancevolume", "openuserlog", "closeuserlog", "traceuser", "tracestack", "traceconditional", "ramprumble");
    static readonly HashSet<string> STAGES = Names("setcurrentstageid", "setstage", "start", "stop", "reset", "completequest", "setobjectivecompleted", "setobjectivedisplayed", "setobjectivefailed", "completeallobjectives", "failallobjectives", "setactive");
    static readonly HashSet<string> ON_THEM = Names("spell", "scroll", "visualeffect", "effectshader", "topic");
    static readonly HashSet<string> HANDS = Names("removeitem", "removeallitems");
    static readonly HashSet<string> GIVEN = Names("activate", "setactorcause", "forcerefto", "forcerefifempty", "moveto", "translatetoref", "splinetranslatetoref", "pushactoraway", "setvehicle", "setenemy", "setally", "setreaction", "setrelationshiprank");
    static readonly HashSet<string> ALIAS_GETS = Names("getreference", "getref", "getactorreference", "getactorref");
    static readonly HashSet<string> DEEDS = Names("additem", "removeitem", "removeallitems", "equipitem", "unequipitem", "unequipall", "dropobject", "addspell", "removespell", "equipspell", "unequipspell", "addshout", "removeshout", "equipshout", "unlockword", "addperk", "removeperk", "dispelspell", "dispelallspells", "moveto", "movetointeractionlocation", "movetomyeditorlocation", "setposition", "translateto", "translatetoref", "splinetranslateto", "splinetranslatetoref", "kill", "killessential", "killsilent", "damageactorvalue", "damageav", "setactorvalue", "setav", "modactorvalue", "modav", "forceactorvalue", "forceav", "restoreactorvalue", "restoreav");
    static bool Extends(string a_type, string a_of) { Script s; for (int d = 0; d < 16 && !string.IsNullOrEmpty(a_type); d++) { if (Is(a_type, a_of)) return true; a_type = scripts.TryGetValue(a_type, out s) ? s.Parent : ""; } return false; }
    static bool Reads(string a_name) { return READS.Any(p => a_name.StartsWith(p, StringComparison.OrdinalIgnoreCase)); }
    // Whether a type and every type it extends could be read.
    static bool Readable(string a_type)
    {
        Script s; if (string.IsNullOrEmpty(a_type)) return false;
        for (int d = 0; d < 16; d++) { if (!scripts.TryGetValue(a_type, out s)) return false; if (string.IsNullOrEmpty(s.Parent)) return true; a_type = s.Parent; }
        return false;
    }

    class Walk
    {
        public Facts Out = new Facts();
        HashSet<string> seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        readonly Dictionary<string, Holds> kept = new Dictionary<string, Holds>(StringComparer.OrdinalIgnoreCase);  // the scripts' variables, the functions' own, what each call returns
        bool grew;

        public void Enter(string a_type)
        {
            for (int round = 0; ; round++)
            {
                grew = false; seen.Clear();
                Call(a_type, a_type, "OnTriggerEnter", new List<Holds> { Holds.Player }, 0);
                if (!grew) return;
                if (round >= 32) { Out.Add(Does.Unread, a_type + ": no end"); return; }
            }
        }

        // The script of a type's chain that declares a variable, and its type.
        static string Declared(string a_type, string a_var, out string a_owner)
        {
            string t; Script s; a_owner = "";
            for (int d = 0; d < 16 && !string.IsNullOrEmpty(a_type) && scripts.TryGetValue(a_type, out s); d++, a_type = s.Parent) if (s.Types.TryGetValue(a_var, out t)) { a_owner = s.Name; return t; }
            return "";
        }
        static string TypeOf(SkyrimFiles.Func f, string a_var)
        {
            if (Is(a_var, "self")) return f.Obj;
            string t, owner;
            return f.Types.TryGetValue(a_var, out t) ? t : Declared(f.Obj, a_var, out owner);
        }
        Holds Kept(string a_key) { Holds h; return kept.TryGetValue(a_key, out h) ? h : Holds.Other; }
        void Join(string a_key, Holds a_holds) { if (a_holds > Kept(a_key)) { kept[a_key] = a_holds; grew = true; } }

        public Holds Call(string a_self, string a_type, string a_name, List<Holds> a_args, int a_depth)
        {
            var versions = Find(a_type, a_name);
            if (versions == null) { if (!Readable(a_type)) Out.Add(Does.Unread, a_type + "." + a_name); return Holds.Other; }
            var key = a_type + "." + a_name + ":" + string.Join("", a_args.Select(p => ((int)p).ToString()).ToArray());
            if (!seen.Add(key)) return Kept(key);
            if (a_depth > 12) { Out.Add(Does.Unread, key + " too deep"); return Holds.Unknown; }
            foreach (var f in versions) Join(key, Run(a_self, f, a_args, a_depth, key));
            return Kept(key);
        }

        Holds Run(string a_self, SkyrimFiles.Func f, List<Holds> a_args, int a_depth, string a_key)
        {
            var temps = new Dictionary<string, Holds>(StringComparer.OrdinalIgnoreCase);  // the compiler's own, each set before it is read
            var result = Holds.Other;
            Func<string, string> place = v => { string owner; if (f.Types.ContainsKey(v)) return a_key + "|" + v; Declared(f.Obj, v, out owner); return (owner.Length > 0 ? owner : a_key + "|") + "." + v; };
            Func<string, bool> temp = v => v.StartsWith("::temp", StringComparison.OrdinalIgnoreCase);
            Func<string, Holds> holds = v =>
            {
                if (v.Length == 0 || Is(v, "self") || Is(v, "::NoneVar")) return Holds.Other;
                if (Named(v, TypeOf(f, v))) return Holds.Player;
                Holds h; return temp(v) ? temps.TryGetValue(v, out h) ? h : Holds.Other : Kept(place(v));
            };
            Action<string, Holds> set = (v, h) => { if (v.Length == 0 || Is(v, "::NoneVar")) return; if (temp(v)) temps[v] = h; else Join(place(v), h); };
            for (int i = 0; i < f.Params.Count && i < a_args.Count; i++) set(f.Params[i], a_args[i]);
            var at = f.Obj + "." + f.Name + ": ";
            foreach (var i in f.Code)
            {
                var a = i.Args;
                if (i.Op == SkyrimFiles.ASSIGN) set(a[0], holds(a[1]));
                else if (i.Op == SkyrimFiles.CAST) set(a[0], Scalar(TypeOf(f, a[0])) ? Holds.Other : holds(a[1]));
                else if (i.Op == PROPGET) set(a[2], Property(Is(a[1], "self") ? f.Obj : TypeOf(f, a[1]), a[0], Is(a[1], "self"), TypeOf(f, a[2])));
                else if (i.Op == PROPSET)
                {
                    bool own = Is(a[1], "self"); var given = holds(a[2]); string owner, var = "::" + a[0] + "_var";
                    Declared(own ? f.Obj : TypeOf(f, a[1]), var, out owner); if (owner.Length > 0) Join(owner + "." + var, given);
                    if (!own) Out.Add(given == Holds.Player ? Does.Player : Does.World, at + "sets " + a[0]);
                }
                else if (i.Op == ARRAYGET) set(a[0], holds(a[1]));
                else if (i.Op == ARRAYSET) { if (holds(a[2]) > holds(a[0])) set(a[0], holds(a[2])); }
                else if (i.Op == RETURN) { var h = a.Count > 0 ? holds(a[0]) : Holds.Other; if (h > result) result = h; }
                else if (i.Op == SkyrimFiles.CALLMETHOD || i.Op == SkyrimFiles.CALLPARENT)
                {
                    bool method = i.Op == SkyrimFiles.CALLMETHOD;
                    var name = a[0]; var on = method ? a[1] : "self"; var dst = method ? a[2] : a[1]; bool self = Is(on, "self");
                    var args = a.Skip(method ? 3 : 2).Select(holds).ToList();
                    Script s;
                    var type = method ? (self ? a_self : TypeOf(f, on)) : (scripts.TryGetValue(f.Obj, out s) ? s.Parent : "");
                    var whom = holds(on); var back = Holds.Other;
                    if (ALIAS_GETS.Contains(name) && (whom == Holds.Player || Extends(type, "alias"))) back = whom == Holds.Player ? Holds.Player : Holds.Unknown;
                    else if (whom == Holds.Player) { if (!Reads(name) && !QUIET.Contains(name)) Out.Add(Does.Player, at + type + "." + name); }
                    else if (whom == Holds.Unknown && DEEDS.Contains(name)) Out.Add(Does.Player, at + type + "." + name + " (unknown)");
                    else if (Coded(type, name)) back = Call(self ? a_self : type, type, name, args, a_depth + 1);
                    else if (!Readable(type)) Out.Add(Does.Unread, at + type + "." + name);
                    else { Native(at, type, name, on, args); if (Is(name, "getcombattarget")) back = Holds.Unknown; }
                    set(dst, back);
                    var timed = self ? a_self : type;
                    if (Is(name, "RegisterForSingleUpdate") || Is(name, "RegisterForUpdate")) Call(timed, timed, "OnUpdate", new List<Holds>(), a_depth + 1);
                    if (Is(name, "RegisterForSingleUpdateGameTime") || Is(name, "RegisterForUpdateGameTime")) Call(timed, timed, "OnUpdateGameTime", new List<Holds>(), a_depth + 1);
                }
                else if (i.Op == SkyrimFiles.CALLSTATIC)
                {
                    var type = a[0]; var name = a[1]; var args = a.Skip(3).Select(holds).ToList(); var back = Holds.Other;
                    if (Coded(type, name)) back = Call(type, type, name, args, a_depth + 1);
                    else if (!Readable(type)) Out.Add(Does.Unread, at + type + "." + name);
                    else
                    {
                        Static(at, type, name);
                        if (Is(type, "game")) back = Is(name, "getplayer") ? Holds.Player : name.StartsWith("GetForm", StringComparison.OrdinalIgnoreCase) || name.StartsWith("Find", StringComparison.OrdinalIgnoreCase) ? Holds.Unknown : Holds.Other;
                    }
                    set(a[2], back);
                }
                else if (i.Op >= 1 && i.Op <= 19 || i.Op == 27 || i.Op == 30 || i.Op == 31) set(a[0], Holds.Other);
                else if (i.Op == 34 || i.Op == 35) set(a[1], Holds.Other);  // looked for in an array: a number
            }
            return result;
        }

        static bool Coded(string a_type, string a_name) { var body = Find(a_type, a_name); return body != null && body.Any(v => v.Code.Count > 0); }
        static bool Scalar(string a_type) { return Is(a_type, "bool") || Is(a_type, "string") || Is(a_type, "int") || Is(a_type, "float"); }
        // A property read, a_own when it is the script's own: another script's reference may be anyone.
        Holds Property(string a_type, string a_name, bool a_own, string a_into)
        {
            string owner, var = "::" + a_name + "_var"; var type = Declared(a_type, var, out owner);
            if (Scalar(a_into)) return Holds.Other;
            if (Named(var, type)) return Holds.Player;
            var h = owner.Length > 0 ? Kept(owner + "." + var) : Holds.Other;
            return !a_own && h == Holds.Other && Extends(a_into, "objectreference") ? Holds.Unknown : h;
        }

        // A variable named for the player holds them, whatever the record puts in it; an actor's, an alias's or a faction's
        // with the player in its name too.
        static bool Named(string a_var, string a_type)
        {
            var n = a_var.StartsWith("::") ? a_var.Substring(2) : a_var; if (n.Length > 4 && n.EndsWith("_var", StringComparison.OrdinalIgnoreCase)) n = n.Substring(0, n.Length - 4);
            if (Is(n, "player") || Is(n, "playerref") || Is(n, "playeractor") || Is(n, "playerreference")) return true;
            return n.IndexOf("player", StringComparison.OrdinalIgnoreCase) >= 0 && (Is(a_type, "actor") || Is(a_type, "referencealias") || Is(a_type, "faction"));
        }

        void Native(string a_at, string a_type, string a_name, string a_on, List<Holds> a_args)
        {
            var what = a_at + a_type + "." + a_name;
            bool given = a_args.Contains(Holds.Player), maybe = given || a_args.Contains(Holds.Unknown);
            if (Is(a_type, "ImageSpaceModifier") || Is(a_type, "MusicType") || Is(a_type, "Message")) { Out.Add(Does.Player, what); return; }
            if (Is(a_type, "Weather")) { Out.Add(Does.Weather, what); return; }
            if (a_name.StartsWith("SendStoryEvent", StringComparison.OrdinalIgnoreCase)) { Out.Add(Does.Story, what); return; }
            if (given && GIVEN.Contains(a_name) || maybe && (ON_THEM.Contains(a_type) || HANDS.Contains(a_name))) { Out.Add(Does.Player, what); return; }
            if (Reads(a_name) || QUIET.Contains(a_name)) return;
            if (STAGES.Contains(a_name) && Extends(a_type, "quest")) { Out.Add(Does.Stage, what); return; }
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
        if (!Readable(a_type)) w.Out.Add(Does.Unread, a_type);
        w.Enter(a_type);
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
