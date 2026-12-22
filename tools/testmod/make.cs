// Writes SCTest.esp and its compiled scripts (tools/testmod/README.md): a small quest plugin of ours for tests, from nothing
// but this file. It names three records of Skyrim.esm by id and holds none of them. The scripts are written as the game reads
// them (.pex, version 3.2, big-endian): no Papyrus compiler is needed. Written for Windows PowerShell 5.1's compiler (C# 5).
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

public static class TestMod
{
    // Skyrim.esm: a marker in Whiterun's inn (the Bannered Mare), gold, the player
    const uint INN = 0x000D7506, GOLD = 0x0000000F, PLAYER = 0x00000014;
    const uint OURS = 0x01000000;
    const uint STORY = OURS | 0x800, CHOICE = OURS | 0x801, MISC = OURS | 0x802, JOB = OURS | 0x803, TRACKER = OURS | 0x804, CALLED = OURS | 0x805, AGAIN = OURS | 0x806, OWN = OURS | 0x807, NEXT = 0x810;
    // A quest's flags (DNAM): starts with the game, sets its stages again, runs once. Its type: none, the misc tab.
    const int STARTS = 0x0001, REPEATS = 0x0008, ONCE = 0x0100, NONE = 0, MISC_TAB = 6;

    class W
    {
        readonly MemoryStream m = new MemoryStream();
        public W U8(int v) { m.WriteByte((byte)v); return this; }
        public W U16(int v) { return Raw(BitConverter.GetBytes((ushort)v)); }
        public W U32(uint v) { return Raw(BitConverter.GetBytes(v)); }
        public W F32(float v) { return Raw(BitConverter.GetBytes(v)); }
        public W Raw(byte[] v) { m.Write(v, 0, v.Length); return this; }
        public W Tag(string v) { return Raw(Encoding.ASCII.GetBytes(v)); }
        public W Str(string v) { return U16(v.Length).Tag(v); }                      // a VMAD's
        public W Sub(string tag, W v) { var b = v.Bytes(); return Tag(tag).U16(b.Length).Raw(b); }
        public W Z(string tag, string v) { return Sub(tag, new W().Tag(v).U8(0)); }  // text ending in a zero
        // the scripts' way round
        public W B16(int v) { return U8(v >> 8).U8(v); }
        public W B32(uint v) { return B16((int)(v >> 16)).B16((int)(v & 0xFFFF)); }
        public W BStr(string v) { return B16(v.Length).Tag(v); }
        public byte[] Bytes() { return m.ToArray(); }
    }

    // ---------------- scripts ----------------

    // A name in a script's code: a variable, a property, a type. Any other string is text.
    class Name { public string N; }
    static Name N(string v) { return new Name { N = v }; }
    static readonly Name SELF = N("self"), NOTHING = N("::NoneVar");

    // One stage's function.
    class Code
    {
        public readonly List<string[]> Locals = new List<string[]> { new[] { "::NoneVar", "None" } };
        public readonly List<KeyValuePair<int, object[]>> Lines = new List<KeyValuePair<int, object[]>>();
        Name Local(string type) { var n = "::temp" + Locals.Count; Locals.Add(new[] { n, type }); return N(n); }
        Code Line(int op, params object[] args) { Lines.Add(new KeyValuePair<int, object[]>(op, args)); return this; }
        static object[] With(object[] head, object[] args) { var a = new object[head.Length + 1 + args.Length]; head.CopyTo(a, 0); a[head.Length] = args.Length; args.CopyTo(a, head.Length + 1); return a; }
        public Code Call(Name on, string function, params object[] args) { return Line(0x17, With(new object[] { N(function), on, NOTHING }, args)); }
        public Code Global(string script, string function, params object[] args) { return Line(0x19, With(new object[] { N(script), N(function), NOTHING }, args)); }
        public Code Assign(Name to, Name from) { return Line(0x0D, to, from); }
        public Code Return(Name what) { return Line(0x1A, what); }
        // Game.GetPlayer().function(args)
        public Code OnPlayer(string function, params object[] args)
        {
            var player = Local("Actor");
            Line(0x19, With(new object[] { N("Game"), N("GetPlayer"), player }, new object[0]));
            return Call(player, function, args);
        }
        // a call whose answer is a Bool nobody reads
        Code Asked(Name on, string function, params object[] args) { return Line(0x17, With(new object[] { N(function), on, Local("Bool") }, args)); }
        public Code Stage(int stage) { return Asked(SELF, "SetStage", stage); }
        public Code Show(int objective) { return Call(SELF, "SetObjectiveDisplayed", objective, true, false); }
        public Code Done(int objective) { return Call(SELF, "SetObjectiveCompleted", objective, true); }
        public Code Start(string quest) { return Asked(N(Var(quest)), "Start"); }
        public Code StageOf(string quest, int stage) { return Asked(N(Var(quest)), "SetStage", stage); }
    }

    static string Var(string property) { return "::" + property + "_var"; }

    static byte[] Pex(string script, string[][] properties, SortedDictionary<int, Code> stages)
    {
        var names = new List<string>();
        Func<string, int> at = s => { int k = names.IndexOf(s); if (k < 0) { k = names.Count; names.Add(s); } return k; };
        Action<W, object> value = (w, v) =>
        {
            if (v == null) w.U8(0);
            else if (v is Name) w.U8(1).B16(at(((Name)v).N));
            else if (v is string) w.U8(2).B16(at((string)v));
            else if (v is int) w.U8(3).B32((uint)(int)v);
            else if (v is float) w.U8(4).B32(BitConverter.ToUInt32(BitConverter.GetBytes((float)v), 0));
            else if (v is bool) w.U8(5).U8((bool)v ? 1 : 0);
            else throw new Exception("a value of no kind: " + v);
        };
        Action<W, string, string, string[][], Code> function = (w, name, answers, takes, code) =>
        {
            w.B16(at(name)).B16(at(answers)).B16(at("")).B32(0).U8(0).B16(takes.Length);
            foreach (var t in takes) w.B16(at(t[0])).B16(at(t[1]));
            w.B16(code.Locals.Count);
            foreach (var l in code.Locals) w.B16(at(l[0])).B16(at(l[1]));
            w.B16(code.Lines.Count);
            foreach (var line in code.Lines) { w.U8(line.Key); foreach (var a in line.Value) value(w, a); }
        };

        var body = new W().B16(at("Quest")).B16(at("")).B32(0).B16(at("")).B16(properties.Length);
        foreach (var p in properties) body.B16(at(Var(p[0]))).B16(at(p[1])).B32(0).U8(0);
        body.B16(properties.Length);
        foreach (var p in properties) body.B16(at(p[0])).B16(at(p[1])).B16(at("")).B32(0).U8(7).B16(at(Var(p[0])));  // read, written, kept in its variable
        body.B16(1).B16(at("")).B16(2 + stages.Count);
        // the two every compiled script has
        function(body, "GetState", "String", new string[0][], new Code().Return(N("::State")));
        function(body, "GotoState", "None", new[] { new[] { "newState", "String" } }, new Code().Call(SELF, "onEndState").Assign(N("::State"), N("newState")).Call(SELF, "onBeginState"));
        foreach (var s in stages) function(body, "Fragment_" + s.Key, "None", new string[0][], s.Value);
        var inside = body.Bytes();

        var tail = new W().U8(0).B16(0).B16(1).B16(at(script)).B32((uint)inside.Length + 4).Raw(inside).Bytes();  // no debug part, no user flags, one script
        var head = new W().B32(0xFA57C0DE).U8(3).U8(2).B16(1).B32(0).B32(0).BStr(script + ".psc").BStr("").BStr("").B16(names.Count);
        foreach (var n in names) head.BStr(n);
        return head.Raw(tail).Bytes();
    }

    // ---------------- records ----------------

    static int records;

    static byte[] Record(string type, uint flags, uint id, W body)
    {
        ++records;
        var b = body.Bytes();
        return new W().Tag(type).U32((uint)b.Length).U32(flags).U32(id).U32(0).U16(44).U16(0).Raw(b).Bytes();
    }

    class Quest
    {
        public uint Id; public string Edid, Name, Script; public int Flags, Type;
        public string Journal = "", Objective = ""; public int End = -1; public bool Alias;
        public string[][] Properties = new string[0][]; public uint[] Forms = new uint[0];
        public SortedDictionary<int, Code> Stages = new SortedDictionary<int, Code>();

        public byte[] Bytes()
        {
            var v = new W().U16(5).U16(2).U16(1).Str(Script).U8(0).U16(Properties.Length);
            for (int k = 0; k < Properties.Length; k++) v.Str(Properties[k][0]).U8(1).U8(1).U16(0).U16(0xFFFF).U32(Forms[k]);
            v.U8(2).U16(Stages.Count).Str(Script);
            foreach (var s in Stages) v.U16(s.Key).U16(0).U32(0).U8(1).Str(Script).Str("Fragment_" + s.Key);
            v.U16(0);
            var w = new W().Z("EDID", Edid).Sub("VMAD", v).Z("FULL", Name).Sub("DNAM", new W().U16(Flags).U8(50).U8(0).U32(0).U32((uint)Type)).Sub("NEXT", new W());
            bool first = true;
            foreach (var s in Stages)
            {
                w.Sub("INDX", new W().U16(s.Key).U8(0).U8(0)).Sub("QSDT", new W().U8(s.Key == End ? 1 : 0));
                if (first && Journal.Length > 0) w.Z("CNAM", Journal);
                first = false;
            }
            w.Sub("QOBJ", new W().U16(10)).Sub("FNAM", new W().U32(0)).Z("NNAM", Objective).Sub("ANAM", new W().U32(Alias ? 1u : 0u));
            if (Alias) w.Sub("ALST", new W().U32(0)).Z("ALID", "Keeper").Sub("FNAM", new W().U32(2)).Sub("ALFR", new W().U32(PLAYER)).Sub("VTCK", new W().U32(0)).Sub("ALED", new W());
            return Record("QUST", 0, Id, w);
        }
    }

    // The story: two quests alike, as one that runs once cannot be started again. A friend plays the first, our player the other.
    static Quest Story(uint a_id, string a_edid, string a_name)
    {
        Func<Code> code = () => new Code();
        var story = new Quest { Id = a_id, Edid = a_edid, Name = a_name, Script = "SCTestStoryStages", Flags = ONCE, Type = NONE, Journal = "A test quest of SkyrimCoop.", Objective = "Test the shared story", End = 100,
            Properties = new[] { new[] { "Inn", "ObjectReference" }, new[] { "Gold", "Form" }, new[] { "Called", "Quest" } }, Forms = new[] { INN, GOLD, CALLED } };
        story.Stages[10] = code().Show(10);
        story.Stages[20] = code().OnPlayer("MoveTo", N(Var("Inn")), 0.0f, 0.0f, 0.0f, true).Stage(21);
        story.Stages[21] = code();
        story.Stages[30] = code().Global("Game", "DisablePlayerControls", true, true, true, false, true, true, true, true, 0).Global("Game", "SetInChargen", true, true, false).Stage(31);
        story.Stages[31] = code();
        story.Stages[35] = code().Global("Game", "EnablePlayerControls", true, true, true, true, true, true, true, true, 0).Global("Game", "SetInChargen", false, false, false);
        story.Stages[40] = code().OnPlayer("RemoveItem", N(Var("Gold")), 100, false, null).Stage(41);
        story.Stages[41] = code();
        story.Stages[60] = code().Start("Called").StageOf("Called", 10).Stage(61);
        story.Stages[61] = code();
        story.Stages[100] = code().Done(10);
        return story;
    }

    static List<Quest> Quests()
    {
        Func<Code> code = () => new Code();
        var none = new string[0][];
        var all = new List<Quest>();

        all.Add(Story(STORY, "SCTestStory", "Test: the story"));
        all.Add(Story(OWN, "SCTestOwn", "Test: the story, our own"));

        var choice = new Quest { Id = CHOICE, Edid = "SCTestChoice", Name = "Test: the choice", Script = "SCTestChoiceStages", Flags = ONCE, Type = NONE, Journal = "A choice of SkyrimCoop's test.", Objective = "Choose" };
        choice.Stages[10] = code().Show(10);
        choice.Stages[20] = code();
        choice.Stages[30] = code();
        all.Add(choice);

        var misc = new Quest { Id = MISC, Edid = "SCTestErrand", Name = "Test: the errand", Script = "SCTestErrandStages", Flags = ONCE, Type = MISC_TAB, Objective = "Run the test's errand", End = 100 };
        misc.Stages[10] = code().Show(10);
        misc.Stages[100] = code().Done(10);
        all.Add(misc);

        var job = new Quest { Id = JOB, Edid = "SCTestJob", Name = "Test: the job", Script = "SCTestJobStages", Flags = 0, Type = MISC_TAB, Objective = "Do a job for <Alias=Keeper>", End = 100, Alias = true };
        job.Stages[10] = code().Show(10);
        job.Stages[100] = code().Done(10);
        all.Add(job);

        var tracker = new Quest { Id = TRACKER, Edid = "SCTestTracker", Name = "Test: the tracker", Script = "SCTestTrackerStages", Flags = STARTS | REPEATS, Type = NONE, Journal = "What the test keeps track of.", Objective = "Keep track" };
        tracker.Stages[10] = code();
        all.Add(tracker);

        var called = new Quest { Id = CALLED, Edid = "SCTestCalled", Name = "Test: started by a script", Script = "SCTestCalledStages", Flags = ONCE, Type = NONE, Journal = "The story's script started this.", Objective = "See that it runs", End = 100 };
        called.Stages[10] = code().Show(10);
        called.Stages[100] = code().Done(10);
        all.Add(called);

        var again = new Quest { Id = AGAIN, Edid = "SCTestAgain", Name = "Test: stages set again", Script = "SCTestAgainStages", Flags = REPEATS, Type = NONE, Journal = "A story whose stages can be set again.", Objective = "Go on with it", End = 100 };
        again.Stages[10] = code().Show(10);
        again.Stages[20] = code();
        again.Stages[100] = code().Done(10);
        all.Add(again);
        return all;
    }

    // Into a_into: SCTest.esp and Scripts\<name>.pex, laid out as in the game's Data folder.
    public static void Write(string a_into)
    {
        records = 0;
        var quests = Quests();
        var scripts = Path.Combine(a_into, "Scripts");
        Directory.CreateDirectory(scripts);
        var inside = new W();
        foreach (var q in quests)
        {
            inside.Raw(q.Bytes());
            File.WriteAllBytes(Path.Combine(scripts, q.Script + ".pex"), Pex(q.Script, q.Properties, q.Stages));
        }
        ++records;
        var held = inside.Bytes();
        var group = new W().Tag("GRUP").U32((uint)held.Length + 24).Tag("QUST").U32(0).U32(0).U32(0).Raw(held).Bytes();
        var head = new W().Sub("HEDR", new W().F32(1.7f).U32((uint)records).U32(NEXT)).Z("CNAM", "SkyrimCoop").Z("SNAM", "A test plugin. Not for play.").Z("MAST", "Skyrim.esm").Sub("DATA", new W().U32(0).U32(0));
        // a light plugin (0x200), as the Creations' are: its forms are FE......
        File.WriteAllBytes(Path.Combine(a_into, "SCTest.esp"), new W().Raw(Record("TES4", 0x200, 0, head)).Raw(group).Bytes());
    }
}
