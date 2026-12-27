using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;

// Read-only scan of Skyrim Special Edition's own files (tools/questscan.ps1 says what it writes): the quests of the
// official masters (Skyrim.esm, Update.esm, Dawnguard.esm, HearthFires.esm, Dragonborn.esm: their QUST records, the
// later file's record of a quest replacing the earlier's, as the game loads them) and the compiled scripts (the .pex in
// Skyrim - Misc.bsa, then the loose ones in Data\Scripts, which the game prefers). Written for Windows PowerShell 5.1's
// compiler (C# 5: no string interpolation, no out variables). The sister project's quest scan (the same reader, for
// Fallout 4's files) is where the walk comes from.
public static class SkyrimFiles
{
    // The official masters, in their load order. A quest's file is its index here.
    public static string[] MASTERS = { "Skyrim.esm", "Update.esm", "Dawnguard.esm", "HearthFires.esm", "Dragonborn.esm" };
    public const string SCRIPTS = "Skyrim - Misc.bsa";

    public static byte[] Inflate(byte[] a_data, int a_offset, int a_length, int a_size)
    {
        using (var ms = new MemoryStream(a_data, a_offset + 2, a_length - 2))
        using (var ds = new DeflateStream(ms, CompressionMode.Decompress))
        {
            var outb = new byte[a_size];
            int read = 0;
            while (read < a_size)
            {
                int n = ds.Read(outb, read, a_size - read);
                if (n <= 0) break;
                read += n;
            }
            return outb;
        }
    }

    // ---------------- ESM: quests ----------------

    // A stage: its index, its INDX flags (0x02 start-up, 0x04 shut-down) and whether a log entry of it completes or
    // fails the quest (QSDT 0x01, 0x02).
    public class Stage { public int Index; public int Flags; public bool Completes; public bool Fails; }

    public class Quest
    {
        public uint Id;            // as the game loads it: the file's index in MASTERS in the top byte
        public int File;           // the master that holds the record the game uses (the last one that has it)
        public string Edid = "";
        public int Type = -1;      // DNAM's quest type: 0 none, 1 main, 2 College, 3 Thieves Guild, 4 Dark Brotherhood,
                                   // 5 Companions, 6 misc, 7 Daedric, 8 side, 9 Civil War, 10 Dawnguard, 11 Dragonborn
        public int Flags;          // DNAM's flags: 0x0001 start game enabled, 0x0100 run once
        public string Event = "";  // ENAM: the Story Manager event that starts it, if any
        public List<Stage> Stages = new List<Stage>();
        public int Objectives;
        public int Named;          // ... whose text names one of its aliases (NNAM)
        public bool Journal;       // a stage writes in the journal (CNAM with a text)
        public bool PlayerLine;    // the player has a line in it: a topic of theirs (DIAL) on a branch
        // its stage fragments: the stage, the script that holds them and each function's name
        public string FragmentScript = "";
        public Dictionary<int, List<string>> Fragments = new Dictionary<int, List<string>>();
        // the scripts attached to the quest (the fragment script among them), and every object property's form, by name
        public List<string> Scripts = new List<string>();
        public Dictionary<string, uint> Forms = new Dictionary<string, uint>(StringComparer.OrdinalIgnoreCase);
        public Dictionary<string, uint> AliasRefs = new Dictionary<string, uint>(StringComparer.OrdinalIgnoreCase);  // an alias's name: the reference its record forces into it (ALFR)

        public List<int> Startup() { return Stages.Where(s => (s.Flags & 0x02) != 0).Select(s => s.Index).ToList(); }
    }

    class Reader
    {
        public byte[] B; public int P; public int End;
        public byte U8() { return B[P++]; }
        public short I16() { var v = BitConverter.ToInt16(B, P); P += 2; return v; }
        public ushort U16() { var v = BitConverter.ToUInt16(B, P); P += 2; return v; }
        public int I32() { var v = BitConverter.ToInt32(B, P); P += 4; return v; }
        public uint U32() { var v = BitConverter.ToUInt32(B, P); P += 4; return v; }
        public string W() { int n = U16(); var s = Encoding.ASCII.GetString(B, P, n); P += n; return s; }
    }

    // The scripts of any record's VMAD (a quest's own, or its aliases'), each with its object properties: the form, and the
    // alias of it the property names (-1: none), and its whole numbers.
    public class Held { public string Script; public Dictionary<string, KeyValuePair<uint, int>> Props = new Dictionary<string, KeyValuePair<uint, int>>(StringComparer.OrdinalIgnoreCase); public Dictionary<string, int> Ints = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase); }

    static void HeldScripts(Reader r, int a_version, int a_format, Func<uint, uint> a_global, List<Held> a_into)
    {
        int count = r.U16();
        for (int i = 0; i < count; i++)
        {
            var h = new Held { Script = r.W() };
            if (a_version >= 4) r.U8();
            int props = r.U16();
            for (int p = 0; p < props; p++)
            {
                var name = r.W();
                int type = r.U8();
                if (a_version >= 4) r.U8();
                if (type == 1)
                {
                    int alias; uint form;
                    if (a_format == 1) { form = r.U32(); alias = r.I16(); r.U16(); }
                    else { r.U16(); alias = r.I16(); form = r.U32(); }
                    h.Props[name] = new KeyValuePair<uint, int>(a_global(form), alias);
                }
                else if (type == 2) r.W();
                else if (type == 3) h.Ints[name] = (int)r.U32();
                else if (type == 4) r.U32();
                else if (type == 5) r.U8();
                else
                {
                    uint n = r.U32();
                    if (type == 12) for (uint k = 0; k < n; k++) r.W();
                    else r.P += (int)(n * (type == 11 ? 8u : type == 15 ? 1u : 4u));
                }
            }
            a_into.Add(h);
        }
    }

    public static List<Held> HeldBy(string a_type, byte[] a_body, int a_at, int a_size, Func<uint, uint> a_global)
    {
        var into = new List<Held>();
        int big = -1;
        for (int s = a_at; s + 6 <= a_at + a_size;)
        {
            var st = Encoding.ASCII.GetString(a_body, s, 4);
            int ss = BitConverter.ToUInt16(a_body, s + 4);
            if (big >= 0) { ss = big; big = -1; }
            if (st == "XXXX") { big = (int)BitConverter.ToUInt32(a_body, s + 6); s += 10; continue; }
            if (st == "VMAD")
            {
                var r = new Reader { B = a_body, P = s + 6, End = s + 6 + ss };
                int version = r.I16(), format = r.I16();
                HeldScripts(r, version, format, a_global, into);
                if (a_type == "QUST" && r.P < r.End)
                {
                    r.U8();
                    int frags = r.U16();
                    r.W();
                    for (int i = 0; i < frags; i++) { r.U16(); r.I16(); r.I32(); r.U8(); r.W(); r.W(); }
                    int aliases = r.U16();
                    for (int i = 0; i < aliases; i++) { r.P += 8; int v = r.I16(), f = r.I16(); HeldScripts(r, v, f, a_global, into); }
                }
                break;
            }
            s += 6 + ss;
        }
        return into;
    }

    // An object value in a VMAD: its form ID (objFormat 2: unused, alias, form; 1: form, alias, unused).
    static uint Object(Reader r, int a_format)
    {
        if (a_format == 1) { var form = r.U32(); r.I16(); r.U16(); return form; }
        r.U16(); r.I16(); return r.U32();
    }

    // The scripts of a VMAD block, with their properties; object properties' forms noted by property name.
    static void Scripts(Reader r, int a_version, int a_format, Quest a_quest, bool a_own, Func<uint, uint> a_global)
    {
        int count = r.U16();
        for (int i = 0; i < count; i++)
        {
            var name = r.W();
            if (a_version >= 4) r.U8();
            if (a_own) a_quest.Scripts.Add(name);
            int props = r.U16();
            for (int p = 0; p < props; p++)
            {
                var pname = r.W();
                int type = r.U8();
                if (a_version >= 4) r.U8();
                switch (type)
                {
                    case 1: { var form = a_global(Object(r, a_format)); if (a_own && !a_quest.Forms.ContainsKey(pname)) a_quest.Forms[pname] = form; break; }
                    case 2: r.W(); break;
                    case 3: case 4: r.U32(); break;
                    case 5: r.U8(); break;
                    case 11: { uint n = r.U32(); for (uint k = 0; k < n; k++) Object(r, a_format); break; }
                    case 12: { uint n = r.U32(); for (uint k = 0; k < n; k++) r.W(); break; }
                    case 13: case 14: { uint n = r.U32(); r.P += (int)(4 * n); break; }
                    case 15: { uint n = r.U32(); r.P += (int)n; break; }
                    default: throw new Exception("VMAD property type " + type);
                }
            }
        }
    }

    // A quest's VMAD: its scripts and properties, then its stage fragments (and its aliases' scripts, not read).
    static void Vmad(byte[] a_body, int a_at, int a_size, Quest a_quest, Func<uint, uint> a_global)
    {
        var r = new Reader { B = a_body, P = a_at, End = a_at + a_size };
        int version = r.I16();
        int format = r.I16();
        Scripts(r, version, format, a_quest, true, a_global);
        if (r.P >= r.End) return;
        r.U8();  // unknown (2)
        int frags = r.U16();
        a_quest.FragmentScript = r.W();
        for (int i = 0; i < frags; i++)
        {
            int stage = r.U16();
            r.I16(); r.I32(); r.U8();
            r.W();  // the script (the fragment script)
            var func = r.W();
            List<string> list;
            if (!a_quest.Fragments.TryGetValue(stage, out list)) { list = new List<string>(); a_quest.Fragments[stage] = list; }
            list.Add(func);
        }
    }

    // A master's own texts, by number (the records of a localized file hold only the numbers), in whichever language the
    // game's Interface archive has: what is read of them is the engine's tags, the same in each.
    static readonly Dictionary<string, Dictionary<uint, string>> strings = new Dictionary<string, Dictionary<uint, string>>(StringComparer.OrdinalIgnoreCase);
    public const string STRINGS = "Skyrim - Interface.bsa";

    public static void Strings(string a_data)
    {
        foreach (var kv in Bsa(Path.Combine(a_data, STRINGS), n => n.EndsWith(".strings", StringComparison.OrdinalIgnoreCase), null))
        {
            var name = Path.GetFileNameWithoutExtension(kv.Key);
            int cut = name.LastIndexOf('_');
            if (cut < 0) continue;
            var b = kv.Value;
            int count = BitConverter.ToInt32(b, 0), start = 8 + 8 * count;
            var texts = new Dictionary<uint, string>();
            for (int i = 0; i < count; i++)
            {
                int at = start + BitConverter.ToInt32(b, 12 + 8 * i), end = at;
                while (end < b.Length && b[end] != 0) end++;
                texts[BitConverter.ToUInt32(b, 8 + 8 * i)] = Encoding.UTF8.GetString(b, at, end - at);
            }
            strings[name.Substring(0, cut)] = texts;
        }
    }

    // A frame of LZ4, as the archives pack a file.
    static byte[] Unpack(byte[] a_in, int a_size)
    {
        var to = new byte[a_size];
        int flags = a_in[4], p = 7 + ((flags & 8) != 0 ? 8 : 0), w = 0;
        while (w < a_size)
        {
            uint head = BitConverter.ToUInt32(a_in, p);
            p += 4;
            if (head == 0) break;
            int len = (int)(head & 0x7FFFFFFF), end = p + len;
            if ((head & 0x80000000) != 0) { Buffer.BlockCopy(a_in, p, to, w, len); w += len; p = end; }
            while (p < end)
            {
                int token = a_in[p++], more;
                int run = token >> 4;
                if (run == 15) do { more = a_in[p++]; run += more; } while (more == 255);
                Buffer.BlockCopy(a_in, p, to, w, run);
                p += run; w += run;
                if (p >= end) break;
                int back = a_in[p] | a_in[p + 1] << 8;
                p += 2;
                int same = token & 15;
                if (same == 15) do { more = a_in[p++]; same += more; } while (more == 255);
                for (same += 4; same > 0; same--, w++) to[w] = to[w - back];
            }
            if ((flags & 16) != 0) p += 4;
        }
        return to;
    }

    static Quest ReadQuest(byte[] a_body, int a_at, int a_size, Func<uint, uint> a_global, Dictionary<uint, string> a_texts)
    {
        var q = new Quest();
        int s = a_at, se = a_at + a_size, big = -1;
        Stage stage = null;
        string alias = "";
        while (s < se)
        {
            string st = Encoding.ASCII.GetString(a_body, s, 4);
            int ss = BitConverter.ToUInt16(a_body, s + 4);
            if (big >= 0) { ss = big; big = -1; }
            if (st == "XXXX") { big = (int)BitConverter.ToUInt32(a_body, s + 6); s += 10; continue; }
            int d = s + 6;
            if (st == "EDID") q.Edid = Encoding.ASCII.GetString(a_body, d, Math.Max(0, ss - 1));
            else if (st == "DNAM" && ss >= 12) { q.Flags = BitConverter.ToUInt16(a_body, d); q.Type = a_body[d + 8]; }
            else if (st == "ENAM" && ss >= 4) q.Event = Encoding.ASCII.GetString(a_body, d, 4);
            else if (st == "INDX" && ss >= 3) { stage = new Stage { Index = BitConverter.ToUInt16(a_body, d), Flags = a_body[d + 2] }; q.Stages.Add(stage); }
            else if (st == "QSDT" && ss >= 1 && stage != null) { stage.Completes |= (a_body[d] & 0x01) != 0; stage.Fails |= (a_body[d] & 0x02) != 0; }
            else if (st == "CNAM" && stage != null) q.Journal |= ss >= 4 && BitConverter.ToUInt32(a_body, d) != 0;  // a localized master's text is its number
            else if (st == "QOBJ") { q.Objectives++; stage = null; }
            else if (st == "NNAM" && q.Objectives > 0 && ss >= 4)
            {
                string text;
                if (a_texts != null && a_texts.TryGetValue(BitConverter.ToUInt32(a_body, d), out text) && text.IndexOf("<Alias", StringComparison.OrdinalIgnoreCase) >= 0) q.Named++;
            }
            else if (st == "VMAD") Vmad(a_body, d, ss, q, a_global);
            else if (st == "ANAM") stage = null;  // the aliases begin
            else if (st == "ALID") alias = Encoding.ASCII.GetString(a_body, d, Math.Max(0, ss - 1));
            else if (st == "ALFR" && ss >= 4) q.AliasRefs[alias] = a_global(BitConverter.ToUInt32(a_body, d));
            s = d + ss;
        }
        return q;
    }

    // The quests of one master, as the game loads them: a record of a quest from one of its masters is that quest
    // changed (it replaces the earlier file's record).
    public static void Quests(string a_path, int a_file, Dictionary<uint, Quest> a_into)
    {
        Dictionary<uint, string> texts;
        strings.TryGetValue(Path.GetFileNameWithoutExtension(a_path), out texts);
        Records(a_path, a_file, "QUST", (id, body, at, size, global) =>
        {
            var q = ReadQuest(body, at, size, global, texts);
            q.Id = id;
            q.File = a_file;
            a_into[q.Id] = q;
        });
    }

    // ---------------- ESM: dialogue ----------------

    // A condition (CTDA): its comparison (0 ==, 1 !=, 2 >, 3 >=, 4 <, 5 <=), whether it is OR'd with the next, the
    // function's index, its first parameter (a form ID as the game loads it, for the functions that take a form) and the
    // value compared to.
    public class Cond { public int Op; public bool Or; public int Func; public uint Param; public float Value; }
    // A topic (DIAL): its editor ID, its quest (QNAM), whether the player says it (DATA's category 0) and whether it is on a
    // branch (BNAM): the engine keeps a player's topic with its quest only by its branch (+3DAA10).
    public class Topic { public uint Id; public string Edid = ""; public uint Quest; public bool OfPlayer; public bool Branch; }
    // A topic info (INFO): its topic (the DIAL whose group holds it), its fragment script (TIF__...) and the forms of that
    // script's object properties by name, its conditions, and the topics it offers next (TCLT: its choices).
    public class Info
    {
        public uint Id; public uint Topic; public string Script = "";
        public Dictionary<string, uint> Forms = new Dictionary<string, uint>(StringComparer.OrdinalIgnoreCase);
        public List<Cond> Conds = new List<Cond>();
        public List<uint> Choices = new List<uint>();
    }

    // The condition functions whose first parameter is a form: GetQuestRunning, GetStage, GetStageDone, GetIsID.
    public static readonly Dictionary<int, string> FORM_FUNCS = new Dictionary<int, string> { { 56, "GetQuestRunning" }, { 58, "GetStage" }, { 59, "GetStageDone" }, { 72, "GetIsID" } };

    // The topics and their infos of one master, as the game loads them (a later file's record replaces the earlier's).
    public static void Dialogue(string a_path, int a_file, Dictionary<uint, Topic> a_topics, Dictionary<uint, Info> a_infos)
    {
        Topic topic = null;
        Group(a_path, a_file, "DIAL", (type, id, body, at, size, global) =>
        {
            if (type == "DIAL")
            {
                topic = new Topic { Id = id };
                for (int s = at, se = at + size; s < se;)
                {
                    string st = Encoding.ASCII.GetString(body, s, 4);
                    int ss = BitConverter.ToUInt16(body, s + 4);
                    int d = s + 6;
                    if (st == "EDID") topic.Edid = Encoding.ASCII.GetString(body, d, Math.Max(0, ss - 1));
                    else if (st == "QNAM" && ss >= 4) topic.Quest = global(BitConverter.ToUInt32(body, d));
                    else if (st == "BNAM" && ss >= 4) topic.Branch = BitConverter.ToUInt32(body, d) != 0;
                    else if (st == "DATA" && ss >= 4) topic.OfPlayer = body[d + 1] == 0;
                    s = d + ss;
                }
                a_topics[id] = topic;
                return;
            }
            if (type != "INFO" || topic == null) return;
            var info = new Info { Id = id, Topic = topic.Id };
            for (int s = at, se = at + size; s < se;)
            {
                string st = Encoding.ASCII.GetString(body, s, 4);
                int ss = BitConverter.ToUInt16(body, s + 4);
                int d = s + 6;
                if (st == "TCLT" && ss >= 4) info.Choices.Add(global(BitConverter.ToUInt32(body, d)));
                else if (st == "CTDA" && ss >= 24)
                {
                    int func = BitConverter.ToUInt16(body, d + 8);
                    uint param = BitConverter.ToUInt32(body, d + 12);
                    info.Conds.Add(new Cond { Op = body[d] >> 5, Or = (body[d] & 0x01) != 0, Func = func, Param = FORM_FUNCS.ContainsKey(func) ? global(param) : param, Value = BitConverter.ToSingle(body, d + 4) });
                }
                else if (st == "VMAD")
                {
                    // its scripts (the fragment script's properties among them), then the fragments: an unknown byte, the
                    // flags (begin, end), the fragment script's name
                    var r = new Reader { B = body, P = d, End = d + ss };
                    int version = r.I16();
                    int format = r.I16();
                    var scratch = new Quest();
                    Scripts(r, version, format, scratch, true, global);
                    info.Forms = scratch.Forms;
                    if (r.P + 2 < r.End) { r.U8(); r.U8(); info.Script = r.W(); }
                }
                s = d + ss;
            }
            a_infos[id] = info;
        });
    }

    // The editor IDs of one master's records of one type, by form ID as the game loads it.
    public static void Edids(string a_path, int a_file, string a_type, Dictionary<uint, string> a_into)
    {
        Records(a_path, a_file, a_type, (id, body, at, size, global) =>
        {
            for (int s = at, se = at + size; s < se;)
            {
                int ss = BitConverter.ToUInt16(body, s + 4);
                if (Encoding.ASCII.GetString(body, s, 4) == "EDID") { a_into[id] = Encoding.ASCII.GetString(body, s + 6, Math.Max(0, ss - 1)); return; }
                s += 6 + ss;
            }
        });
    }

    // A placed actor (ACHR): its base (NAME), the cell it is in (its editor ID, or its worldspace's with the cell's grid;
    // a persistent one is in its worldspace's persistent cell, no grid) and where it stands (DATA).
    public class Placed { public uint Id; public uint Base; public string Cell = ""; public float X, Y, Z; }

    // The actors of one master placed from any of a_bases, as the game loads them.
    public static void PlacedActors(string a_path, int a_file, HashSet<uint> a_bases, Dictionary<uint, Placed> a_into)
    {
        foreach (var group in new[] { "CELL", "WRLD" })
        {
            string world = "", cell = "";
            Group(a_path, a_file, group, (type, id, body, at, size, global) =>
            {
                string edid = "", grid = "";
                uint baseId = 0;
                float x = 0, y = 0, z = 0;
                int big = -1;
                for (int s = at, se = at + size; s + 6 <= se;)
                {
                    string st = Encoding.ASCII.GetString(body, s, 4);
                    int ss = BitConverter.ToUInt16(body, s + 4);
                    if (big >= 0) { ss = big; big = -1; }
                    if (st == "XXXX") { big = (int)BitConverter.ToUInt32(body, s + 6); s += 10; continue; }
                    int d = s + 6;
                    if (st == "EDID") edid = Encoding.ASCII.GetString(body, d, Math.Max(0, ss - 1));
                    else if (st == "XCLC" && ss >= 8) grid = string.Format("{0},{1}", BitConverter.ToInt32(body, d), BitConverter.ToInt32(body, d + 4));
                    else if (st == "NAME" && ss >= 4) baseId = global(BitConverter.ToUInt32(body, d));
                    else if (st == "DATA" && ss >= 12 && type == "ACHR") { x = BitConverter.ToSingle(body, d); y = BitConverter.ToSingle(body, d + 4); z = BitConverter.ToSingle(body, d + 8); }
                    s = d + ss;
                }
                if (type == "WRLD") world = edid;
                else if (type == "CELL") cell = edid.Length > 0 ? edid : group == "WRLD" ? world + (grid.Length > 0 ? "(" + grid + ")" : "(persistent)") : "";
                else if (type == "ACHR" && a_bases.Contains(baseId)) a_into[id] = new Placed { Id = id, Base = baseId, Cell = cell, X = x, Y = y, Z = z };
            });
        }
    }

    // The forms a script's property of that name holds on the references of one master's cells that carry the script.
    public static void ScriptedForms(string a_path, int a_file, string a_script, string a_property, HashSet<uint> a_into)
    {
        foreach (var group in new[] { "CELL", "WRLD" })
            Group(a_path, a_file, group, (type, id, body, at, size, global) =>
            {
                if (type != "REFR") return;
                for (int s = at, se = at + size; s + 6 <= se;)
                {
                    int ss = BitConverter.ToUInt16(body, s + 4);
                    var st = Encoding.ASCII.GetString(body, s, 4);
                    if (st == "XXXX") return;  // no scripts that long are looked for
                    if (st == "VMAD")
                    {
                        var r = new Reader { B = body, P = s + 6, End = s + 6 + ss };
                        int version = r.I16(), format = r.I16();
                        var one = new Quest();
                        Scripts(r, version, format, one, true, global);
                        uint form;
                        if (one.Scripts.Contains(a_script, StringComparer.OrdinalIgnoreCase) && one.Forms.TryGetValue(a_property, out form)) a_into.Add(form);
                        return;
                    }
                    s += 6 + ss;
                }
            });
    }

    // ---------------- ESM: image spaces ----------------

    // An image space modifier (IMAD): whether it plays over a time and ends (DNAM: animatable, then its duration in
    // seconds), or stays on until a script takes it off.
    public class Imod { public uint Id; public string Edid = ""; public bool Animatable; public float Duration; }

    public static void Imods(string a_path, int a_file, Dictionary<uint, Imod> a_into)
    {
        Records(a_path, a_file, "IMAD", (id, body, at, size, global) =>
        {
            var m = new Imod { Id = id };
            for (int s = at, se = at + size; s < se;)
            {
                string st = Encoding.ASCII.GetString(body, s, 4);
                int ss = BitConverter.ToUInt16(body, s + 4);
                int d = s + 6;
                if (st == "EDID") m.Edid = Encoding.ASCII.GetString(body, d, Math.Max(0, ss - 1));
                else if (st == "DNAM" && ss >= 8) { m.Animatable = BitConverter.ToUInt32(body, d) != 0; m.Duration = BitConverter.ToSingle(body, d + 4); }
                s = d + ss;
            }
            a_into[id] = m;
        });
    }

    // The records of one type in one master, as the game loads them: each record's form ID as the game loads it (the
    // file's index in MASTERS in its top byte), its body (inflated if compressed: the body, where it starts, its size)
    // and a_global, which turns a form ID read in that body into the game's. Deleted records are skipped.
    public static void Records(string a_path, int a_file, string a_type, Action<uint, byte[], int, int, Func<uint, uint>> a_each)
    {
        Group(a_path, a_file, a_type, (type, id, body, at, size, global) => { if (type == a_type) a_each(id, body, at, size, global); });
    }

    // Every record in one master's top group of a_group, in the file's order, whatever its type (a topic's group holds
    // the INFO records of each DIAL after it), as Records gives them, each with its type.
    public static void Group(string a_path, int a_file, string a_group, Action<string, uint, byte[], int, int, Func<uint, uint>> a_each)
    {
        using (var fs = File.OpenRead(a_path))
        using (var br = new BinaryReader(fs))
        {
            var head = br.ReadBytes(24);
            uint hsize = BitConverter.ToUInt32(head, 4);
            var hbody = br.ReadBytes((int)hsize);
            var masters = new List<string>();
            for (int s = 0; s < hbody.Length; s += 6 + BitConverter.ToUInt16(hbody, s + 4))
                if (Encoding.ASCII.GetString(hbody, s, 4) == "MAST") masters.Add(Encoding.ASCII.GetString(hbody, s + 6, BitConverter.ToUInt16(hbody, s + 4) - 1));
            // a form ID in this file as the game loads it: its top byte indexes the file's own masters, then the file itself
            Func<uint, uint> loaded = a_id =>
            {
                int index = (int)(a_id >> 24);
                int file = index < masters.Count ? Array.IndexOf(MASTERS, masters[index]) : a_file;
                return file < 0 ? 0xFFFFFFFF : (a_id & 0x00FFFFFF) | ((uint)file << 24);
            };
            while (fs.Position < fs.Length)
            {
                var gh = br.ReadBytes(24);
                uint gsize = BitConverter.ToUInt32(gh, 4);
                if (Encoding.ASCII.GetString(gh, 8, 4) != a_group) { fs.Position += gsize - 24; continue; }
                var all = br.ReadBytes((int)gsize - 24);
                int p = 0;
                while (p < all.Length)
                {
                    string rt = Encoding.ASCII.GetString(all, p, 4);
                    uint rsize = BitConverter.ToUInt32(all, p + 4);
                    if (rt == "GRUP") { p += 24; continue; }
                    uint flags = BitConverter.ToUInt32(all, p + 8);
                    uint id = BitConverter.ToUInt32(all, p + 12);
                    byte[] body; int bo, bl;
                    if ((flags & 0x40000) != 0) { bl = (int)BitConverter.ToUInt32(all, p + 24); body = Inflate(all, p + 28, (int)rsize - 4, bl); bo = 0; }
                    else { body = all; bo = p + 24; bl = (int)rsize; }
                    p += 24 + (int)rsize;
                    if ((flags & 0x20) != 0) continue;  // deleted
                    uint gid = loaded(id);
                    if (gid == 0xFFFFFFFF) continue;
                    a_each(rt, gid, body, bo, bl, loaded);
                }
                break;
            }
        }
    }

    // ---------------- BSA (version 105) ----------------

    // The files of a BSA a_want takes (by "folder\name"), read whole. Compressed files (LZ4 in version 105) are not read:
    // the scripts' archive holds none (the scan says so if it ever does).
    public static Dictionary<string, byte[]> Bsa(string a_path, Func<string, bool> a_want, List<string> a_compressed)
    {
        var result = new Dictionary<string, byte[]>(StringComparer.OrdinalIgnoreCase);
        using (var fs = File.OpenRead(a_path))
        using (var br = new BinaryReader(fs))
        {
            if (br.ReadUInt32() != 0x00415342) throw new Exception(a_path + ": not a BSA");
            uint version = br.ReadUInt32();
            if (version != 105) throw new Exception(a_path + ": BSA version " + version + " (Special Edition's is 105)");
            br.ReadUInt32();
            uint archive = br.ReadUInt32();
            uint folders = br.ReadUInt32(), files = br.ReadUInt32();
            br.ReadUInt32(); br.ReadUInt32(); br.ReadUInt32();
            bool names = (archive & 0x1) != 0, compressed = (archive & 0x4) != 0, embedded = (archive & 0x100) != 0;
            if (!names || (archive & 0x2) == 0) throw new Exception(a_path + ": no file names");
            var counts = new uint[folders];
            for (int i = 0; i < folders; i++) { br.ReadUInt64(); counts[i] = br.ReadUInt32(); br.ReadUInt32(); br.ReadUInt64(); }
            var folderOf = new List<string>(); var sizes = new List<uint>(); var offsets = new List<uint>();
            for (int i = 0; i < folders; i++)
            {
                int len = br.ReadByte();
                var folder = Encoding.ASCII.GetString(br.ReadBytes(len)).TrimEnd('\0');
                for (int k = 0; k < counts[i]; k++) { br.ReadUInt64(); sizes.Add(br.ReadUInt32()); offsets.Add(br.ReadUInt32()); folderOf.Add(folder); }
            }
            var fileNames = new List<string>();
            var sb = new StringBuilder();
            while (fileNames.Count < files)
            {
                int c = br.ReadByte();
                if (c == 0) { fileNames.Add(sb.ToString()); sb.Clear(); } else sb.Append((char)c);
            }
            for (int i = 0; i < files; i++)
            {
                var full = folderOf[i] + "\\" + fileNames[i];
                if (!a_want(full)) continue;
                uint size = sizes[i];
                bool packed = compressed ^ ((size & 0x40000000) != 0);
                size &= 0x3FFFFFFF;
                fs.Position = offsets[i];
                if (embedded) { int n = br.ReadByte(); br.ReadBytes(n); size -= (uint)(n + 1); }
                if (packed && a_compressed != null) { a_compressed.Add(full); continue; }
                if (packed)
                {
                    int whole = (int)br.ReadUInt32();
                    result[full] = Unpack(br.ReadBytes((int)size - 4), whole);
                    continue;
                }
                result[full] = br.ReadBytes((int)size);
            }
        }
        return result;
    }

    // ---------------- PEX (Skyrim's, version 3.2) ----------------

    public class Instr { public int Op; public List<string> Args = new List<string>(); }
    public class Func
    {
        public string Obj; public string State; public string Name; public List<Instr> Code = new List<Instr>();
        // each parameter's and local's type, by name, so a call on one can be followed into its script
        public Dictionary<string, string> Types = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        public List<string> Params = new List<string>();  // in order
    }
    // a script object: its parent, and its properties' and variables' types by name
    public class Obj { public string Name; public string Parent = ""; public Dictionary<string, string> Types = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase); }

    // Skyrim's compiled scripts are big-endian (Fallout 4's are not).
    class PR
    {
        public byte[] B; public int P; public string[] S;
        public byte U8() { return B[P++]; }
        public ushort U16() { var v = (ushort)((B[P] << 8) | B[P + 1]); P += 2; return v; }
        public uint U32() { var v = ((uint)B[P] << 24) | ((uint)B[P + 1] << 16) | ((uint)B[P + 2] << 8) | B[P + 3]; P += 4; return v; }
        public ulong U64() { ulong hi = U32(); return (hi << 32) | U32(); }
        public string W() { int n = U16(); var s = Encoding.ASCII.GetString(B, P, n); P += n; return s; }
        public string Str() { return S[U16()]; }
        public string Var()
        {
            byte t = U8();
            switch (t)
            {
                case 0: return "None";
                case 1: return S[U16()];
                case 2: return "\"" + S[U16()] + "\"";
                case 3: return ((int)U32()).ToString();
                case 4: { var f = BitConverter.ToSingle(BitConverter.GetBytes(U32()), 0); return f.ToString(System.Globalization.CultureInfo.InvariantCulture); }
                case 5: return U8() != 0 ? "True" : "False";
                default: throw new Exception("var type " + t);
            }
        }
    }

    // Each opcode's fixed arguments (0x00 nop to 0x23 array_rfindelement); callmethod, callparent and callstatic have a
    // count and that many more.
    static readonly int[] ARGS = { 0, 3, 3, 3, 3, 3, 3, 3, 3, 3, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 1, 2, 2, 3, 2, 3, 1, 3, 3, 3, 2, 2, 3, 3, 4, 4 };
    public static readonly string[] OPS = { "nop", "iadd", "fadd", "isub", "fsub", "imul", "fmul", "idiv", "fdiv", "imod", "not", "ineg", "fneg", "assign", "cast", "cmp_eq", "cmp_lt", "cmp_le", "cmp_gt", "cmp_ge", "jmp", "jmpt", "jmpf", "callmethod", "callparent", "callstatic", "return", "strcat", "propget", "propset", "array_create", "array_length", "array_getelement", "array_setelement", "array_findelement", "array_rfindelement" };
    public const int JMP = 20, JMPT = 21, JMPF = 22, CALLMETHOD = 23, CALLPARENT = 24, CALLSTATIC = 25, RETURN = 26, ASSIGN = 13, CAST = 14, CMP_EQ = 15, NOT = 10, PROPGET = 28, PROPSET = 29;

    static Func ReadFunc(PR r, string a_obj, string a_state, string a_name)
    {
        var f = new Func { Obj = a_obj, State = a_state, Name = a_name };
        r.U16(); r.U16(); r.U32(); r.U8();  // return type, doc, user flags, flags
        int pc = r.U16(); for (int i = 0; i < pc; i++) { var n = r.Str(); f.Types[n] = r.Str(); f.Params.Add(n); }
        int lc = r.U16(); for (int i = 0; i < lc; i++) { var n = r.Str(); f.Types[n] = r.Str(); }
        int ic = r.U16();
        for (int i = 0; i < ic; i++)
        {
            var ins = new Instr { Op = r.U8() };
            if (ins.Op >= ARGS.Length) throw new Exception("opcode " + ins.Op);
            for (int a = 0; a < ARGS[ins.Op]; a++) ins.Args.Add(r.Var());
            if (ins.Op == CALLMETHOD || ins.Op == CALLPARENT || ins.Op == CALLSTATIC)
            {
                int cnt = int.Parse(r.Var());
                for (int a = 0; a < cnt; a++) ins.Args.Add(r.Var());
            }
            f.Code.Add(ins);
        }
        return f;
    }

    public static List<Func> Pex(byte[] a_b, out List<Obj> a_objs)
    {
        a_objs = new List<Obj>();
        var r = new PR { B = a_b };
        if (r.U32() != 0xFA57C0DE) throw new Exception("magic");
        r.U8(); r.U8(); r.U16(); r.U64(); r.W(); r.W(); r.W();
        int sc = r.U16(); r.S = new string[sc]; for (int i = 0; i < sc; i++) r.S[i] = r.W();
        if (r.U8() != 0)
        {
            r.U64();
            int fc = r.U16(); for (int i = 0; i < fc; i++) { r.U16(); r.U16(); r.U16(); r.U8(); int l = r.U16(); r.P += 2 * l; }
        }
        int uf = r.U16(); for (int i = 0; i < uf; i++) { r.U16(); r.U8(); }
        var funcs = new List<Func>();
        int oc = r.U16();
        for (int o = 0; o < oc; o++)
        {
            string oname = r.Str(); r.U32();
            var obj = new Obj { Name = oname, Parent = r.Str() }; a_objs.Add(obj);
            r.U16(); r.U32(); r.U16();  // doc, user flags, auto state
            int vc = r.U16(); for (int v = 0; v < vc; v++) { var vn = r.Str(); obj.Types[vn] = r.Str(); r.U32(); r.Var(); }
            int pcnt = r.U16();
            for (int p = 0; p < pcnt; p++)
            {
                string pn = r.Str(); obj.Types[pn] = r.Str(); r.U16(); r.U32(); byte fl = r.U8();
                if ((fl & 4) != 0) r.U16();
                else { if ((fl & 1) != 0) ReadFunc(r, oname, "", pn + ".get"); if ((fl & 2) != 0) ReadFunc(r, oname, "", pn + ".set"); }
            }
            int stc = r.U16();
            for (int s = 0; s < stc; s++)
            {
                string sn = r.Str(); int fc = r.U16();
                for (int k = 0; k < fc; k++) { string fn = r.Str(); funcs.Add(ReadFunc(r, oname, sn, fn)); }
            }
        }
        return funcs;
    }

    public static string Text(Instr a_i) { return OPS[a_i.Op] + " " + string.Join(", ", a_i.Args.ToArray()); }
}

// Every quest and script of the masters, read once.
public static class Game
{
    public class Script { public SkyrimFiles.Obj Obj; public Dictionary<string, SkyrimFiles.Func> Funcs = new Dictionary<string, SkyrimFiles.Func>(StringComparer.OrdinalIgnoreCase); }

    public static readonly Dictionary<uint, SkyrimFiles.Quest> quests = new Dictionary<uint, SkyrimFiles.Quest>();
    public static readonly Dictionary<string, SkyrimFiles.Quest> byEdid = new Dictionary<string, SkyrimFiles.Quest>(StringComparer.OrdinalIgnoreCase);
    public static readonly Dictionary<string, Script> scripts = new Dictionary<string, Script>(StringComparer.OrdinalIgnoreCase);
    // the quest a script is attached to, when it is attached to one quest only (a template on several says nothing)
    public static readonly Dictionary<string, SkyrimFiles.Quest> questOfScript = new Dictionary<string, SkyrimFiles.Quest>(StringComparer.OrdinalIgnoreCase);
    // the image space modifiers, by form ID and by editor ID
    public static readonly Dictionary<uint, SkyrimFiles.Imod> imods = new Dictionary<uint, SkyrimFiles.Imod>();
    public static readonly Dictionary<string, SkyrimFiles.Imod> imodByEdid = new Dictionary<string, SkyrimFiles.Imod>(StringComparer.OrdinalIgnoreCase);
    public static readonly List<string> notes = new List<string>();
    // every function, those of a script's states too (Script.Funcs holds the first of each name only)
    public static readonly List<SkyrimFiles.Func> allFuncs = new List<SkyrimFiles.Func>();

    static void AddScript(string a_name, byte[] a_pex)
    {
        List<SkyrimFiles.Obj> objs; List<SkyrimFiles.Func> funcs;
        try { funcs = SkyrimFiles.Pex(a_pex, out objs); }
        catch (Exception e) { notes.Add("# unread script " + a_name + ": " + e.Message); return; }
        foreach (var o in objs) scripts[o.Name] = new Script { Obj = o };
        allFuncs.AddRange(funcs);
        foreach (var f in funcs) { Script s; if (scripts.TryGetValue(f.Obj, out s) && !s.Funcs.ContainsKey(f.Name)) s.Funcs[f.Name] = f; }
    }

    static string data = "";
    static readonly Dictionary<string, uint> placedForms = new Dictionary<string, uint>(StringComparer.OrdinalIgnoreCase);

    // The one form a property of a placed object's script holds, 0 when no reference has it or they differ: read from the
    // masters' cells the first time it is asked for (some seconds).
    public static uint PlacedForm(string a_script, string a_property)
    {
        uint form;
        var key = a_script + "." + a_property;
        if (placedForms.TryGetValue(key, out form)) return form;
        var forms = new HashSet<uint>();
        for (int file = 0; file < SkyrimFiles.MASTERS.Length; file++)
        {
            var path = Path.Combine(data, SkyrimFiles.MASTERS[file]);
            if (File.Exists(path)) SkyrimFiles.ScriptedForms(path, file, a_script, a_property, forms);
        }
        return placedForms[key] = forms.Count == 1 ? forms.First() : 0;
    }

    public static void Load(string a_data)
    {
        if (quests.Count > 0) return;
        data = a_data;
        SkyrimFiles.Strings(a_data);
        for (int file = 0; file < SkyrimFiles.MASTERS.Length; file++)
        {
            var path = Path.Combine(a_data, SkyrimFiles.MASTERS[file]);
            if (!File.Exists(path)) { notes.Add("# not installed: " + SkyrimFiles.MASTERS[file]); continue; }
            SkyrimFiles.Quests(path, file, quests);
            SkyrimFiles.Imods(path, file, imods);
        }
        var topics = new Dictionary<uint, SkyrimFiles.Topic>();
        var infos = new Dictionary<uint, SkyrimFiles.Info>();
        for (int file = 0; file < SkyrimFiles.MASTERS.Length; file++)
        {
            var path = Path.Combine(a_data, SkyrimFiles.MASTERS[file]);
            if (File.Exists(path)) SkyrimFiles.Dialogue(path, file, topics, infos);
        }
        foreach (var t in topics.Values)
        {
            SkyrimFiles.Quest q;
            if (t.OfPlayer && t.Branch && quests.TryGetValue(t.Quest, out q)) q.PlayerLine = true;
        }
        foreach (var q in quests.Values)
        {
            if (q.Edid.Length > 0 && !byEdid.ContainsKey(q.Edid)) byEdid[q.Edid] = q;
        }
        foreach (var m in imods.Values)
            if (m.Edid.Length > 0 && !imodByEdid.ContainsKey(m.Edid)) imodByEdid[m.Edid] = m;
        var shared = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var q in quests.Values)
            foreach (var name in q.Scripts.Distinct(StringComparer.OrdinalIgnoreCase))
            {
                if (questOfScript.ContainsKey(name)) { questOfScript.Remove(name); shared.Add(name); }
                else if (!shared.Contains(name)) questOfScript[name] = q;
            }
        var compressed = new List<string>();
        foreach (var kv in SkyrimFiles.Bsa(Path.Combine(a_data, SkyrimFiles.SCRIPTS), n => n.EndsWith(".pex", StringComparison.OrdinalIgnoreCase), compressed))
            AddScript(kv.Key, kv.Value);
        foreach (var c in compressed) notes.Add("# compressed, not read: " + c);
        var loose = Path.Combine(a_data, "Scripts");
        if (Directory.Exists(loose))
            foreach (var path in Directory.GetFiles(loose, "*.pex")) AddScript(path, File.ReadAllBytes(path));
    }

    // The class a game gives a quest by its record (src/game/QuestRules.h, Classify), less the hand list of each
    // player's own quests: what a session could share.
    public static bool Once(SkyrimFiles.Quest a_q) { return (a_q.Flags & 0x0100) != 0 || (a_q.Flags & 0x0009) == 0x0001; }
    public static bool Again(SkyrimFiles.Quest a_q) { return (a_q.Flags & 0x0101) == 0; }
    public static bool NamesTargets(SkyrimFiles.Quest a_q) { return a_q.Named > 0 && 2 * a_q.Named >= a_q.Objectives; }
    public static bool Told(SkyrimFiles.Quest a_q) { return a_q.Journal || a_q.PlayerLine; }
    public static bool Typed(SkyrimFiles.Quest a_q)
    {
        if (a_q.Edid.Length == 0 || a_q.Type > 11) return false;
        if (a_q.Type == 6) return a_q.Objectives > 0 && (Once(a_q) || Again(a_q)) && !(a_q.Event.Length > 0 && (a_q.Flags & 0x0100) == 0 && !Told(a_q));
        return a_q.Type >= 1 || (a_q.Objectives > 0 && Told(a_q) && (Once(a_q) || Again(a_q)));
    }
    public static bool Radiant(SkyrimFiles.Quest a_q) { return a_q.Event.Length > 0 ? (a_q.Flags & 0x0100) == 0 : (a_q.Type == 0 || a_q.Type == 6) && Again(a_q) && NamesTargets(a_q); }
}

// The stages that move the player, or take their screen, controls or saving away: a stage's own fragment (Direct: MoveTo,
// SetPosition or TranslateTo of the player, a door the player is made to use, Game.FastTravel, Game.FadeOutGame, an image
// space that stays on (not a flash), a race menu, Game.DisablePlayerControls taking anything, Game.SetPlayerAIDriven,
// the player restrained, made not to move or their AI off, Game.SetInChargen), or what it calls (its quest's own script
// through kmyQuest or self, any script a property or local is typed with, a few calls deep, a branch on a literal
// argument followed one way) and the stages it sets (SetStage on its own quest or on a quest property) or the quests it
// starts (Start: their start-up stages). The player is a variable got from Game.GetPlayer, a property of the quest that
// holds form 0x14, or (where the form is not known) one named for the player. What src/game/StageRows.h's rows are
// (tools/questscan.ps1 -Write writes it). What it does not see: a scene, a package or a dialogue line a stage starts
// (their own fragments run in every game that runs the scene), a magic effect, and a reference reached through a
// variable set at run time.
public static class MoveScan
{
    static bool Is(string a, string b) { return a.Equals(b, StringComparison.OrdinalIgnoreCase); }
    static string Bare(string a_var) { var n = a_var.Replace("::", ""); return n.EndsWith("_var", StringComparison.OrdinalIgnoreCase) ? n.Substring(0, n.Length - 4) : n; }
    static bool Literal(string a) { int n; double x; return a == "True" || a == "False" || a == "None" || a.StartsWith("\"") || int.TryParse(a, out n) || double.TryParse(a, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out x); }

    static SkyrimFiles.Func Find(string a_type, string a_func, out string a_owner)
    {
        a_owner = null;
        for (int depth = 0; !string.IsNullOrEmpty(a_type) && depth < 16; depth++)
        {
            Game.Script s;
            if (!Game.scripts.TryGetValue(a_type, out s)) return null;
            SkyrimFiles.Func f;
            if (s.Funcs.TryGetValue(a_func, out f)) { a_owner = a_type; return f; }
            a_type = s.Obj.Parent;
        }
        return null;
    }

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

    // The variables of a function that hold its own quest: self (a quest's script, a fragment), kmyQuest and __temp (a
    // fragment's own), GetOwningQuest()'s result, and what is assigned or cast from one of them.
    static HashSet<string> OwnVars(SkyrimFiles.Func f)
    {
        var own = new HashSet<string>(StringComparer.OrdinalIgnoreCase) { "self", "kmyQuest", "__temp" };
        for (bool more = true; more;)
        {
            more = false;
            foreach (var i in f.Code)
            {
                string dst = null;
                if (i.Op == SkyrimFiles.CALLMETHOD && Is(i.Args[0], "GetOwningQuest") && Is(i.Args[1], "self")) dst = i.Args[2];
                else if ((i.Op == SkyrimFiles.ASSIGN || i.Op == SkyrimFiles.CAST) && own.Contains(i.Args[1])) dst = i.Args[0];
                if (dst != null && !Is(dst, "::nonevar") && own.Add(dst)) more = true;
            }
        }
        return own;
    }

    // The quest a variable of a_quest's scripts names: a property of the quest whose form is a quest, else a property or
    // variable named as a quest's editor ID (with or without a leading p).
    static SkyrimFiles.Quest QuestOf(string a_var, SkyrimFiles.Quest a_quest)
    {
        var n = Bare(a_var);
        uint form;
        SkyrimFiles.Quest q;
        if (a_quest != null && a_quest.Forms.TryGetValue(n, out form))
        {
            // the property's form as the game loads it: the quest's own file's masters come first, in MASTERS's order
            if (Game.quests.TryGetValue(form, out q)) return q;
        }
        if (Game.byEdid.TryGetValue(n, out q)) return q;
        if (n.Length > 1 && (n[0] == 'p' || n[0] == 'P') && Game.byEdid.TryGetValue(n.Substring(1), out q)) return q;
        return null;
    }

    // The quest a call's object is, at a_at in a_code: as QuestOf names it, else what its variable was last given before the
    // call: a property of a quest's own script (kmyQuest.pOtherQuest), or another variable. A temporary is used again and
    // again, so the last thing written to it is the one that counts.
    static SkyrimFiles.Quest QuestAt(List<SkyrimFiles.Instr> a_code, int a_at, string a_var, SkyrimFiles.Quest a_quest, HashSet<string> a_own)
    {
        for (int step = 0; step < 16; step++)
        {
            int n = a_at - 1;
            while (n >= 0 && !Is(Written(a_code[n]), a_var)) n--;
            // self, a parameter, a variable or property of the script (kmyQuest is written once, in every fragment's head)
            if (n < 0 || Is(a_var, "self") || Is(a_var, "kmyQuest")) return a_own.Contains(a_var) ? a_quest : QuestOf(a_var, a_quest);
            var i = a_code[n];
            if (i.Op == SkyrimFiles.PROPGET)
            {
                var from = QuestAt(a_code, n, i.Args[1], a_quest, a_own);
                uint form; SkyrimFiles.Quest q;
                if (from == null || !from.Forms.TryGetValue(Bare(i.Args[0]), out form)) return null;
                return Game.quests.TryGetValue(form, out q) ? q : null;
            }
            if (i.Op == SkyrimFiles.CALLMETHOD && Is(i.Args[0], "GetOwningQuest") && Is(i.Args[1], "self")) return a_quest;
            if (i.Op != SkyrimFiles.ASSIGN && i.Op != SkyrimFiles.CAST) return QuestOf(a_var, a_quest);
            a_var = i.Args[1];
            a_at = n;
        }
        return null;
    }

    // The variable an instruction writes ("": none).
    static string Written(SkyrimFiles.Instr i)
    {
        if (i.Op == SkyrimFiles.JMP || i.Op == SkyrimFiles.JMPT || i.Op == SkyrimFiles.JMPF || i.Op == SkyrimFiles.RETURN || i.Op == SkyrimFiles.PROPSET || i.Args.Count == 0) return "";
        return i.Op == SkyrimFiles.CALLMETHOD || i.Op == SkyrimFiles.CALLSTATIC || i.Op == SkyrimFiles.PROPGET ? i.Args[2] : i.Op == SkyrimFiles.CALLPARENT ? i.Args[1] : i.Args[0];
    }

    // The instructions a call can run, in order: with the literal arguments it is called with (null: not known), a branch
    // on a parameter compared to a constant goes one way.
    static List<SkyrimFiles.Instr> Reachable(SkyrimFiles.Func f, string[] a_args)
    {
        var known = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        for (int k = 0; a_args != null && k < a_args.Length && k < f.Params.Count; k++) if (a_args[k] != null) known[f.Params[k]] = a_args[k];
        Func<string, string> value = v => Literal(v) ? v : known.ContainsKey(v) ? known[v] : null;
        var writes = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        foreach (var i in f.Code)
        {
            if (i.Op == SkyrimFiles.JMP || i.Op == SkyrimFiles.JMPT || i.Op == SkyrimFiles.JMPF || i.Op == SkyrimFiles.RETURN || i.Args.Count == 0) continue;
            var dst = i.Op == SkyrimFiles.CALLMETHOD || i.Op == SkyrimFiles.CALLSTATIC ? i.Args[2] : i.Op == SkyrimFiles.CALLPARENT ? i.Args[1] : i.Args[0];
            writes[dst] = writes.ContainsKey(dst) ? writes[dst] + 1 : 1;
        }
        foreach (var w in writes) if (w.Value > 0) known.Remove(w.Key);
        foreach (var i in f.Code)
        {
            if (i.Args.Count == 0 || (writes.ContainsKey(i.Args[0]) && writes[i.Args[0]] > 1)) continue;
            if (i.Op == SkyrimFiles.CMP_EQ) { var a = value(i.Args[1]); var b = value(i.Args[2]); if (a != null && b != null) known[i.Args[0]] = a.Equals(b, StringComparison.OrdinalIgnoreCase) ? "True" : "False"; }
            if (i.Op == SkyrimFiles.NOT) { var a = value(i.Args[1]); if (a == "True" || a == "False") known[i.Args[0]] = a == "True" ? "False" : "True"; }
            if (i.Op == SkyrimFiles.ASSIGN) { var a = value(i.Args[1]); if (a != null) known[i.Args[0]] = a; }
        }
        var seen = new bool[f.Code.Count + 1];
        var todo = new Stack<int>(); todo.Push(0);
        while (todo.Count > 0)
        {
            int pc = todo.Pop();
            if (pc < 0 || pc >= f.Code.Count || seen[pc]) continue;
            seen[pc] = true;
            var i = f.Code[pc];
            int off;
            if (i.Op == SkyrimFiles.RETURN) continue;
            if (i.Op == SkyrimFiles.JMP && int.TryParse(i.Args[0], out off)) { todo.Push(pc + off); continue; }
            if ((i.Op == SkyrimFiles.JMPT || i.Op == SkyrimFiles.JMPF) && int.TryParse(i.Args[1], out off))
            {
                var c = value(i.Args[0]);
                bool jumps = i.Op == SkyrimFiles.JMPT ? c == "True" : c == "False", falls = i.Op == SkyrimFiles.JMPT ? c == "False" : c == "True";
                if (c != "True" && c != "False") { jumps = true; falls = true; }
                if (jumps) todo.Push(pc + off);
                if (falls) todo.Push(pc + 1);
                continue;
            }
            todo.Push(pc + 1);
        }
        var code = new List<SkyrimFiles.Instr>();
        for (int k = 0; k < f.Code.Count; k++) if (seen[k]) code.Add(f.Code[k]);
        return code;
    }

    // What a re-check of a row takes as given (Clear): a quest at a stage or later, or the player not in a cell.
    public class Given
    {
        public SkyrimFiles.Quest Quest; public int Stage;  // Quest is at Stage or past it
        public uint Cell;                                  // the player is not in this cell
        public string Text() { return Quest != null ? "while " + Quest.Edid + " is at " + Stage + " or past it" : "while the player is not in cell " + Cell.ToString("X8"); }
        // What the comparison a_op of a value read ("stage:ID", "cell:player") and a_with is then: "True", "False" or null.
        public string Compare(int a_op, string a_read, string a_with, uint a_form)
        {
            int n;
            if (Quest != null && a_read == "stage:" + Quest.Id.ToString("X8") && int.TryParse(a_with, out n))
            {
                if (a_op == SkyrimFiles.CMP_EQ && n < Stage) return "False";
                if (a_op == SkyrimFiles.CMP_EQ + 1 && n <= Stage) return "False";  // <
                if (a_op == SkyrimFiles.CMP_EQ + 2 && n < Stage) return "False";   // <=
                if (a_op == SkyrimFiles.CMP_EQ + 3 && n < Stage) return "True";    // >
                if (a_op == SkyrimFiles.CMP_EQ + 4 && n <= Stage) return "True";   // >=
            }
            if (Cell != 0 && a_read == "cell:player" && a_op == SkyrimFiles.CMP_EQ && a_form == Cell) return "False";
            return null;
        }
    }

    // The form a variable of a function's script holds: a property of its quest, else of the placed objects that carry the
    // script (0: not known).
    static uint FormOf(string a_var, SkyrimFiles.Func f, SkyrimFiles.Quest a_quest)
    {
        uint form;
        if (a_quest != null) return a_quest.Forms.TryGetValue(Bare(a_var), out form) ? form : 0;
        return Game.PlacedForm(f.Obj, Bare(a_var));
    }

    // The instructions a call can run with a_given taken as true: every path followed with what it knows of its own
    // variables (a compiled 'a and b' is a chain of jumps on one variable, so a path is what tells them apart). Null: too
    // many paths to follow (the caller then takes them all). a_met: told each (value read, compared with) on the way.
    static List<SkyrimFiles.Instr> ReachableGiven(SkyrimFiles.Func f, string[] a_args, SkyrimFiles.Quest a_quest, HashSet<string> a_own, Given a_given, Action<string, string, uint> a_met)
    {
        const int MAX_PATHS = 20000;
        // a property (::Name_var) or a state is another function's to change too; only the function's own are followed
        Func<string, bool> tracked = v => !v.EndsWith("_var", StringComparison.OrdinalIgnoreCase) && !Is(v, "::State") && !Is(v, "::nonevar");
        var env0 = new SortedDictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        for (int k = 0; a_args != null && k < a_args.Length && k < f.Params.Count; k++) if (a_args[k] != null) env0[f.Params[k]] = a_args[k];
        var seen = new bool[f.Code.Count + 1];
        var been = new HashSet<string>();
        var todo = new Stack<KeyValuePair<int, SortedDictionary<string, string>>>();
        todo.Push(new KeyValuePair<int, SortedDictionary<string, string>>(0, env0));
        while (todo.Count > 0)
        {
            var at = todo.Pop(); int pc = at.Key; var env = at.Value;
            if (pc < 0 || pc >= f.Code.Count) continue;
            if (!been.Add(pc + "|" + string.Join(";", env.Select(e => e.Key.ToLowerInvariant() + "=" + e.Value).ToArray()))) continue;
            if (been.Count > MAX_PATHS) return null;
            seen[pc] = true;
            var i = f.Code[pc];
            Func<string, string> value = v => Literal(v) ? v : env.ContainsKey(v) ? env[v] : null;
            Action<int, SortedDictionary<string, string>> go = (to, e) => todo.Push(new KeyValuePair<int, SortedDictionary<string, string>>(to, e));
            Func<string, string, SortedDictionary<string, string>> with = (v, x) =>
            {
                var e = new SortedDictionary<string, string>(env, StringComparer.OrdinalIgnoreCase);
                if (x == null || !tracked(v)) e.Remove(v); else e[v] = x;
                return e;
            };
            int off;
            if (i.Op == SkyrimFiles.RETURN) continue;
            if (i.Op == SkyrimFiles.JMP && int.TryParse(i.Args[0], out off)) { go(pc + off, env); continue; }
            if ((i.Op == SkyrimFiles.JMPT || i.Op == SkyrimFiles.JMPF) && int.TryParse(i.Args[1], out off))
            {
                var c = value(i.Args[0]);
                bool onTrue = i.Op == SkyrimFiles.JMPT;
                if (c != "False") go(onTrue ? pc + off : pc + 1, Literal(i.Args[0]) ? env : with(i.Args[0], "True"));
                if (c != "True") go(onTrue ? pc + 1 : pc + off, Literal(i.Args[0]) ? env : with(i.Args[0], "False"));
                continue;
            }
            string dst = null, res = null;
            if (i.Op == SkyrimFiles.CALLMETHOD)
            {
                dst = i.Args[2];
                if (Is(i.Args[0], "GetStage") || Is(i.Args[0], "GetCurrentStageID"))
                {
                    var q = a_own.Contains(i.Args[1]) ? a_quest : QuestOf(i.Args[1], a_quest);
                    if (q != null) res = "stage:" + q.Id.ToString("X8");
                }
                else if (Is(i.Args[0], "GetParentCell") && (value(i.Args[1]) == "player" || PlayerName(i.Args[1]) || PlayerForm(i.Args[1], a_quest))) res = "cell:player";
            }
            else if (i.Op == SkyrimFiles.CALLSTATIC) { dst = i.Args[2]; if (Is(i.Args[0], "game") && Is(i.Args[1], "GetPlayer")) res = "player"; }
            else if (i.Op == SkyrimFiles.CALLPARENT) dst = i.Args[1];
            else if (i.Args.Count > 0) dst = i.Args[0];
            if (i.Op == SkyrimFiles.ASSIGN) res = value(i.Args[1]);
            // a cast keeps what is followed here; of a literal only a truth value (a number's text would change)
            if (i.Op == SkyrimFiles.CAST) { var v = value(i.Args[1]); if (v != null && (v == "True" || v == "False" || v.IndexOf(':') > 0 || v == "player")) res = v; }
            if (i.Op == SkyrimFiles.NOT) { var v = value(i.Args[1]); if (v == "True" || v == "False") res = v == "True" ? "False" : "True"; }
            if (i.Op >= SkyrimFiles.CMP_EQ && i.Op <= SkyrimFiles.CMP_EQ + 4)
            {
                var a = value(i.Args[1]); var b = value(i.Args[2]);
                if (a != null && b != null && i.Op == SkyrimFiles.CMP_EQ && Literal(a) && Literal(b)) res = a.Equals(b, StringComparison.OrdinalIgnoreCase) ? "True" : "False";
                else if (a != null && a.IndexOf(':') > 0)
                {
                    var to = b != null && Literal(b) ? b : i.Args[2];
                    var form = a == "cell:player" ? FormOf(to, f, a_quest) : 0;
                    if (a_met != null) a_met(a, to, form);
                    if (a_given != null) res = a_given.Compare(i.Op, a, to, form);
                }
            }
            go(pc + 1, dst == null ? env : with(dst, res));
        }
        var code = new List<SkyrimFiles.Instr>();
        for (int k = 0; k < f.Code.Count; k++) if (seen[k]) code.Add(f.Code[k]);
        return code;
    }

    static readonly string[] GETREF = { "GetReference", "GetRef", "GetActorRef", "GetActorReference" };

    // A property or alias named for the player (PlayerRef, pPlayerRef, Alias_Player, TG05PlayerAlias), not for someone
    // of theirs (Alias_PlayerHousecarl, PlayerHorse). The fallback where the form is not known (PlayerForm).
    public static bool PlayerName(string a_var)
    {
        var n = Bare(a_var).ToLowerInvariant();
        if (n.StartsWith("alias_")) n = n.Substring(6);
        return n == "player" || n == "pplayer" || n.EndsWith("playerref") || n.EndsWith("playeralias");
    }

    // A property of a_quest's scripts that holds the player's own reference (form 0x00000014), whatever it is called
    // (ThePlayer, PlayerActor, ...): the quest's record gives each object property's form.
    public static bool PlayerForm(string a_var, SkyrimFiles.Quest a_quest)
    {
        uint form;
        return a_quest != null && a_quest.Forms.TryGetValue(Bare(a_var), out form) && form == 0x00000014;
    }

    // The image space modifier a variable holds, when known: the form a quest property of that name holds, else one whose
    // editor ID is the name (the Creation Kit fills a property in by the editor ID it is named for), else null.
    public static SkyrimFiles.Imod ImodOf(string a_var, SkyrimFiles.Quest a_quest)
    {
        uint form; SkyrimFiles.Imod m;
        if (a_quest != null && a_quest.Forms.TryGetValue(Bare(a_var), out form)) return Game.imods.TryGetValue(form, out m) ? m : null;
        return Game.imodByEdid.TryGetValue(Bare(a_var), out m) ? m : null;
    }

    // Whether an image space put on the screen with Apply or PopTo goes off by itself soon: one that plays a few seconds
    // and ends (DNAM: animatable, a duration up to BRIEF seconds; a glow, a blur, a flash). One that is not known (a
    // variable set at run time, a property of a script on a reference) counts as staying: a row that fires too often
    // costs a stage made only with its friend near, a missed one a friend left behind a held screen.
    public const float BRIEF = 10;
    public static bool Brief(string a_imod, SkyrimFiles.Quest a_quest)
    {
        var m = ImodOf(a_imod, a_quest);
        return m != null && m.Animatable && m.Duration > 0 && m.Duration <= BRIEF;
    }

    // Whether a call's argument a_at (counted from its first parameter) is anything but the literal False: True, or a value
    // known only at run time (a variable, a parameter), which may be True. Left out (a default): a_default.
    static bool Takes(SkyrimFiles.Instr a_i, int a_first, int a_at, bool a_default)
    {
        int k = a_first + a_at;
        if (k >= a_i.Args.Count) return a_default;
        return !Is(a_i.Args[k], "False") && !Is(a_i.Args[k], "0");
    }

    static readonly string[] MOVES = { "MoveTo", "MoveToNode", "MoveToMyEditorLocation", "MoveToInteractionLocation", "MoveToPackageLocation", "SetPosition",
        "TranslateTo", "TranslateToRef", "SplineTranslateTo", "SplineTranslateToRef", "SplineTranslateToRefNode" };

    // What a function's own code does to the player that is looked for (not through what it calls), or null: it moves
    // them (MoveTo and its kin, SetPosition, TranslateTo, a door they are made to use, Game.FastTravel), takes their
    // screen and leaves it so (Game.FadeOutGame, an image space that stays on: Brief; a race menu), their controls
    // (Game.DisablePlayerControls taking anything, Game.SetPlayerAIDriven), freezes them (SetRestrained, SetDontMove,
    // EnableAI(False)), takes all they carry (RemoveAllItems) or stops saving and waiting (Game.SetInChargen). An argument known only at run time counts as
    // taking: a row that fires too often costs a stage made only with its friend near, a missed one a frozen friend.
    // A fade or an image space the same code takes off again further on, with no branch or loop between (a wait is
    // fine: the Greybeards' word fade, white for two seconds), is a flash, not a hold. One taken off only past a branch,
    // in a loop waiting on the player (Molag Bal's haunting) or by another stage stays a hold.
    // a_f: the function (the types of its variables); a_quest: the quest whose script or fragment it is, when known.
    public static string Direct(List<SkyrimFiles.Instr> a_code, SkyrimFiles.Func a_f, SkyrimFiles.Quest a_quest)
    {
        var players = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        Func<string, bool> player = v => players.Contains(v) || PlayerName(v) || PlayerForm(v, a_quest);
        // the first of each kind, said by the worst: a move, then all they carry taken, the player frozen, controls,
        // chargen, the screen
        var found = new string[6];
        Action<int, string> note = (k, w) => { if (found[k] == null) found[k] = w; };
        // what is on the screen and not yet taken off in straight code: (an image space's variable, "|crossfade|" or
        // "|fade|"; what it is), held for good at the next branch or the end
        var pending = new List<KeyValuePair<string, string>>();
        Action<string> off = k => pending.RemoveAll(p => Is(p.Key, k));
        Action<string, string> put = (k, w) => pending.Add(new KeyValuePair<string, string>(k, w));
        Action held = () => { foreach (var p in pending) note(5, p.Value); pending.Clear(); };
        foreach (var i in a_code)
        {
            if (i.Op == SkyrimFiles.JMP || i.Op == SkyrimFiles.JMPT || i.Op == SkyrimFiles.JMPF) { held(); continue; }
            // only one cross-fade is on at a time: RemoveCrossFade takes it off
            if (i.Op == SkyrimFiles.CALLSTATIC && Is(i.Args[0], "ImageSpaceModifier") && Is(i.Args[1], "RemoveCrossFade")) { off("|crossfade|"); continue; }
            if (i.Op == SkyrimFiles.CALLSTATIC && Is(i.Args[0], "game"))
            {
                var m = i.Args[1];
                if (Is(m, "GetPlayer")) { players.Add(i.Args[2]); continue; }
                if (Is(m, "FastTravel")) note(0, "Game.FastTravel " + Bare(i.Args.Count > 3 ? i.Args[3] : ""));
                // abMovement, abFighting, abCamSwitch, abLooking, abSneaking, abMenu, abActivate, abJournalTabs: any one
                if (Is(m, "DisablePlayerControls") && (i.Args.Count <= 3 || Enumerable.Range(0, 8).Any(k => Takes(i, 3, k, false)))) note(3, "Game.DisablePlayerControls");
                if (Is(m, "SetPlayerAIDriven") && Takes(i, 3, 0, true)) note(3, "Game.SetPlayerAIDriven");
                if (Is(m, "SetInChargen") && (Takes(i, 3, 0, false) || Takes(i, 3, 1, false))) note(4, "Game.SetInChargen");
                // FadeOutGame(abFadingOut, abBlackFade, afSecsBeforeFade, afFadeDuration): fading out stays black (or white)
                // until faded in; fading in holds the screen as it is for afSecsBeforeFade first (FadeOutGame(False, True,
                // 50, 1) holds black for 50 s), and a short one ends any fade.
                if (Is(m, "FadeOutGame"))
                {
                    if (Takes(i, 3, 0, false)) { put("|fade|", "Game.FadeOutGame"); continue; }
                    off("|fade|");
                    float secs;
                    if (!(i.Args.Count > 5 && float.TryParse(i.Args[5], System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out secs) && secs <= BRIEF))
                        put("|fade|", "Game.FadeOutGame holding " + Bare(i.Args.Count > 5 ? i.Args[5] : "?") + " s");
                }
                if (Is(m, "ShowRaceMenu") || Is(m, "ShowLimitedRaceMenu")) note(5, "Game." + m);
                continue;
            }
            if (i.Op == SkyrimFiles.ASSIGN || i.Op == SkyrimFiles.CAST) { if (player(i.Args[1])) players.Add(i.Args[0]); else players.Remove(i.Args[0]); continue; }
            if (i.Op != SkyrimFiles.CALLMETHOD) continue;
            var name = i.Args[0]; var self = i.Args[1];
            if (GETREF.Any(g => Is(name, g)) && (PlayerName(self) || PlayerForm(self, a_quest))) { players.Add(i.Args[2]); continue; }
            if (MOVES.Any(n => Is(name, n)) && player(self))
                note(0, (Is(name, "SetPosition") || name.IndexOf("Translate", StringComparison.OrdinalIgnoreCase) >= 0 ? name : "MoveTo") + " " + Bare(i.Args.Count > 3 ? i.Args[3] : ""));
            if (Is(name, "Activate") && i.Args.Count > 3 && player(i.Args[3]) && Bare(self).IndexOf("Door", StringComparison.OrdinalIgnoreCase) >= 0) note(0, "the player through " + Bare(self));
            if ((Is(name, "SetRestrained") || Is(name, "SetDontMove")) && player(self) && Takes(i, 3, 0, true)) note(2, name + " on the player");
            if (Is(name, "EnableAI") && player(self) && i.Args.Count > 3 && !Is(i.Args[3], "True") && !Is(i.Args[3], "1")) note(2, "EnableAI(False) on the player");
            if (Is(name, "RemoveAllItems") && player(self)) note(1, "RemoveAllItems of the player");
            if (a_f != null && Is(TypeOf(a_f, self) ?? "", "ImageSpaceModifier"))
            {
                // Apply: on until Remove (or played out if brief); PopTo: this one off, the target on; ApplyCrossFade: in
                // place of the cross-fade before, on until RemoveCrossFade
                var to = Is(name, "PopTo") && i.Args.Count > 3 ? i.Args[3] : self;
                if (Is(name, "Remove") || Is(name, "PopTo")) off(Bare(self));
                if ((Is(name, "Apply") || Is(name, "PopTo")) && !Brief(to, a_quest)) put(Bare(to), "ImageSpaceModifier." + name + " " + Bare(to));
                if (Is(name, "ApplyCrossFade")) { off("|crossfade|"); put("|crossfade|", "ImageSpaceModifier." + name + " " + Bare(self)); }
            }
            players.Remove(i.Args[2]);
        }
        held();
        return found.FirstOrDefault(w => w != null);
    }

    // What a row's chain ends in, as src/game/StageRule.h's StageEffect.
    public static string Effect(string a_why)
    {
        var at = a_why.LastIndexOf(": ", StringComparison.Ordinal);
        var w = at >= 0 ? a_why.Substring(at + 2) : a_why;
        if (w.StartsWith("Game.FadeOutGame") || w.StartsWith("ImageSpaceModifier.") || w.StartsWith("Game.Show")) return "kScreen";
        if (w.StartsWith("Game.DisablePlayerControls") || w.StartsWith("Game.SetPlayerAIDriven")) return "kControls";
        if (w.StartsWith("SetRestrained") || w.StartsWith("SetDontMove") || w.StartsWith("EnableAI")) return "kFrozen";
        if (w.StartsWith("Game.SetInChargen")) return "kChargen";
        if (w.StartsWith("RemoveAllItems")) return "kItems";
        return "kMove";
    }

    // A walk through what a function or a stage runs (the sister project's MoveScan.Walk, for Skyrim's scripts).
    public class Walk
    {
        public Func<List<SkyrimFiles.Instr>, SkyrimFiles.Func, SkyrimFiles.Quest, string> Direct;
        // Set for a re-check of a row (Clear): the paths followed one by one, with this taken as given (null: nothing).
        public bool ByPath; public Given Given; public Action<string, string, uint> Met;
        // Told each call on the way, with the quest its script is of and the quest its object is (null: not known); OwnOnly: the stages set and the quests started on the way are not followed (Debts).
        public Action<SkyrimFiles.Func, SkyrimFiles.Instr, SkyrimFiles.Quest, SkyrimFiles.Quest> Call; public bool OwnOnly;
        readonly Dictionary<string, string> funcs = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        readonly Dictionary<string, string> stages = new Dictionary<string, string>();

        // What a function does that is looked for, itself or through what it calls and sets, or null: the chain of what it
        // calls and sets, ending in Direct's answer. a_quest: the quest whose script or fragment it is, when known.
        public string Function(SkyrimFiles.Func f, string[] a_args, SkyrimFiles.Quest a_quest, HashSet<string> a_seen)
        {
            var key = f.Obj + "." + f.State + "." + f.Name + "(" + (a_args == null ? "" : string.Join(",", a_args.Select(a => a ?? "?").ToArray())) + ")@" + (a_quest == null ? "" : a_quest.Id.ToString("X8"));
            string cached;
            if (funcs.TryGetValue(key, out cached)) return cached;
            if (!a_seen.Add(key)) return null;
            var own = OwnVars(f);
            var code = (ByPath ? ReachableGiven(f, a_args, a_quest, own, Given, Met) : null) ?? Reachable(f, a_args);
            string why = Direct(code, f, a_quest);
            if (why != null) why = f.Obj + "." + f.Name + ": " + why;
            for (int n = 0; why == null && n < code.Count; n++)
            {
                var i = code[n];
                if (i.Op != SkyrimFiles.CALLMETHOD && i.Op != SkyrimFiles.CALLPARENT && i.Op != SkyrimFiles.CALLSTATIC) continue;
                if (Call != null) Call(f, i, a_quest, i.Op == SkyrimFiles.CALLMETHOD ? QuestAt(code, n, i.Args[1], a_quest, own) : null);
                if (i.Op == SkyrimFiles.CALLMETHOD && (Is(i.Args[0], "SetStage") || Is(i.Args[0], "SetCurrentStageID") || Is(i.Args[0], "Start")))
                {
                    if (OwnOnly) continue;
                    var target = QuestAt(code, n, i.Args[1], a_quest, own);
                    if (target == null) continue;
                    bool mine = target == a_quest;
                    var list = new List<int>();
                    int s;
                    // a stage set is the stage's own fragment; a quest started runs its start-up stages (a stage set on a
                    // quest that is not running starts it too, but a script sets a stage of a quest it knows is running:
                    // MQ102 10 ends Helgen by MQ101 900, which never runs MQ101's start again)
                    if (!Is(i.Args[0], "Start") && i.Args.Count > 3 && int.TryParse(i.Args[3], out s)) list.Add(s);
                    if (!mine && Is(i.Args[0], "Start")) list.AddRange(target.Startup());
                    foreach (var st in list)
                    {
                        var w = Stage(target, st, a_seen);
                        if (w != null) { why = (mine ? "" : target.Edid + " ") + st + " -> " + w; break; }
                    }
                    continue;
                }
                string type, name;
                if (i.Op == SkyrimFiles.CALLSTATIC) { type = i.Args[0]; name = i.Args[1]; }
                else if (i.Op == SkyrimFiles.CALLPARENT) { Game.Script sc; type = Game.scripts.TryGetValue(f.Obj, out sc) ? sc.Obj.Parent : null; name = i.Args[0]; }
                else { type = TypeOf(f, i.Args[1]); name = i.Args[0]; }
                if (type == null) continue;
                string owner;
                var g = Find(type, name, out owner);
                if (g == null) continue;
                // a call on the quest's own script keeps the quest; one through a variable typed with the script of exactly
                // one quest is that quest's; any other script's is no quest's
                SkyrimFiles.Quest q = null;
                if (i.Op == SkyrimFiles.CALLPARENT) q = a_quest;
                else if (i.Op == SkyrimFiles.CALLMETHOD && (q = QuestAt(code, n, i.Args[1], a_quest, own)) == null) Game.questOfScript.TryGetValue(type, out q);
                int first = i.Op == SkyrimFiles.CALLPARENT ? 2 : 3;
                var args = i.Args.Skip(first).Select(a => Literal(a) ? a : null).ToArray();
                var w2 = Function(g, args, q, a_seen);
                if (w2 != null) why = owner + "." + name + " -> " + w2;
            }
            a_seen.Remove(key);
            // only finds are kept: a none found while a caller up the chain was still open may have missed a cycle through it
            if (why != null) funcs[key] = why;
            return why;
        }

        public string Stage(SkyrimFiles.Quest a_quest, int a_stage, HashSet<string> a_seen)
        {
            var key = a_quest.Id.ToString("X8") + ":" + a_stage;
            string cached;
            if (stages.TryGetValue(key, out cached)) return cached;
            if (!a_seen.Add(key)) return null;
            string why = null;
            List<string> names;
            Game.Script script;
            if (a_quest.Fragments.TryGetValue(a_stage, out names) && Game.scripts.TryGetValue(a_quest.FragmentScript, out script))
                foreach (var name in names)
                {
                    SkyrimFiles.Func f;
                    if (!script.Funcs.TryGetValue(name, out f)) continue;
                    why = Function(f, null, a_quest, a_seen);
                    if (why != null) break;
                }
            a_seen.Remove(key);
            if (why != null) stages[key] = why;
            return why;
        }

        public string Stage(SkyrimFiles.Quest a_quest, int a_stage) { return Stage(a_quest, a_stage, new HashSet<string>()); }
    }

    public static readonly Walk moves = new Walk { Direct = Direct };

    // What makes a row's effect not happen (null: nothing the scan knows): a comparison met on the way that, taken the
    // other way, leaves nothing the walk finds. A quest at a stage or later, or the player not in a cell.
    static Given Clear(SkyrimFiles.Quest a_quest, int a_stage)
    {
        var met = new HashSet<string>();
        var look = new Walk { Direct = (c, f, q) => null, ByPath = true };
        var cells = new HashSet<uint>(); var stages = new List<Given>();
        look.Met = (read, with, form) =>
        {
            int n; SkyrimFiles.Quest q;
            if (!met.Add(read + "|" + with + "|" + form)) return;
            if (read == "cell:player") { if (form != 0) cells.Add(form); return; }
            if (!int.TryParse(with, out n) || !Game.quests.TryGetValue(Convert.ToUInt32(read.Substring(6), 16), out q)) return;
            stages.Add(new Given { Quest = q, Stage = n }); stages.Add(new Given { Quest = q, Stage = n + 1 });
        };
        look.Stage(a_quest, a_stage);
        // its own quest is at this stage as its fragment runs: a comparison that settles is no row at all
        var all = new List<Given> { new Given { Quest = a_quest, Stage = a_stage } };
        all.AddRange(cells.Select(c => new Given { Cell = c }));
        all.AddRange(stages.OrderBy(g => g.Stage));
        foreach (var g in all) if (new Walk { Direct = Direct, ByPath = true, Given = g }.Stage(a_quest, a_stage) == null) return g;
        return null;
    }

    // What a stage's own fragment does for good beside the row's effect, itself or through its quest's scripts: the words of
    // power it teaches the player ("word", the property's name and form) and the other quests it starts or sets a stage of
    // ("quest", the stage, -1 for a plain start). A stage of its own quest that it sets is told by itself in a session and
    // has its own row, so it is not followed.
    public class Debt { public string Kind; public string Name; public uint Form; public SkyrimFiles.Quest Quest; public int Stage = -1; }
    public static List<Debt> Debts(SkyrimFiles.Quest a_quest, int a_stage)
    {
        var debts = new List<Debt>();
        var look = new Walk { Direct = (c, f, q) => null, ByPath = true, OwnOnly = true };
        look.Call = (f, i, q, t) =>
        {
            uint form;
            if (i.Op == SkyrimFiles.CALLSTATIC && Is(i.Args[0], "game") && (Is(i.Args[1], "TeachWord") || Is(i.Args[1], "UnlockWord")))
            {
                if (q == null || !q.Forms.TryGetValue(Bare(i.Args[3]), out form)) { Game.notes.Add("# " + a_quest.Edid + " " + a_stage + " teaches a word the scan cannot name: " + i.Args[3]); return; }
                if (!debts.Any(d => d.Kind == "word" && d.Form == form)) debts.Add(new Debt { Kind = "word", Name = Bare(i.Args[3]), Form = form });
            }
            if (i.Op == SkyrimFiles.CALLMETHOD && (Is(i.Args[0], "Start") || Is(i.Args[0], "SetStage") || Is(i.Args[0], "SetCurrentStageID")))
            {
                int s;
                if (t == null || t == a_quest) return;
                if (Is(i.Args[0], "Start") || i.Args.Count <= 3 || !int.TryParse(i.Args[3], out s)) s = -1;
                if (!debts.Any(d => d.Quest == t && d.Stage == s)) debts.Add(new Debt { Kind = "quest", Name = t.Edid, Form = t.Id, Quest = t, Stage = s });
            }
        };
        look.Stage(a_quest, a_stage);
        return debts;
    }

    // The things a stage's own fragment gives our player, itself or through the stages of a quest no session shares that it
    // starts (DA15Return swaps the quest's Wabbajack for the real one): the list or item, how many, and what is taken for it
    // (a thing taken from the player by the call before, 0: none).
    public class Gift { public string Name; public uint Form; public int Count; public uint Instead; }
    static void Gifts(SkyrimFiles.Quest a_quest, int a_stage, HashSet<string> a_seen, List<Gift> a_into)
    {
        if (!a_seen.Add(a_quest.Edid + " " + a_stage)) return;
        List<string> names; Game.Script script;
        if (!a_quest.Fragments.TryGetValue(a_stage, out names) || !Game.scripts.TryGetValue(a_quest.FragmentScript, out script)) return;
        foreach (var name in names)
        {
            SkyrimFiles.Func f;
            if (!script.Funcs.TryGetValue(name, out f)) continue;
            var own = OwnVars(f);
            uint taken = 0;
            for (int n = 0; n < f.Code.Count; n++)
            {
                var i = f.Code[n]; int num;
                if (i.Op != SkyrimFiles.CALLMETHOD) continue;
                if (Is(i.Args[0], "AddItem") || Is(i.Args[0], "RemoveItem"))
                {
                    if (i.Args.Count < 5 || !Whence(f.Code, n, i.Args[1], f, a_quest, own).Player) continue;
                    var what = Whence(f.Code, n, i.Args[3], f, a_quest, own);
                    if (Is(i.Args[0], "RemoveItem")) { taken = what.Form; continue; }
                    if (what.Form == 0 || !int.TryParse(i.Args[4], out num)) { Game.notes.Add("# " + a_quest.Edid + " " + a_stage + " gives an item the scan cannot name: " + what.Name); continue; }
                    a_into.Add(new Gift { Name = what.Name, Form = what.Form, Count = num, Instead = taken });
                    taken = 0;
                }
                if (!(Is(i.Args[0], "SetStage") || Is(i.Args[0], "SetCurrentStageID") || Is(i.Args[0], "Start"))) continue;
                var to = QuestAt(f.Code, n, i.Args[1], a_quest, own);
                if (to == null || (Game.Typed(to) && a_seen.Count == 1) || (to != a_quest && Game.Typed(to))) continue;  // a shared quest's stage is told by itself
                if (Is(i.Args[0], "Start")) { foreach (var s in to.Startup()) Gifts(to, s, a_seen, a_into); }
                else if (i.Args.Count > 3 && int.TryParse(i.Args[3], out num)) Gifts(to, num, a_seen, a_into);
            }
        }
    }

    // ... those a game that drops a row's stage owes its player: of a stage something in the game sets (one only the console
    // sets is a jump ahead for testing), of a quest that is not each game's own.
    static Dictionary<string, List<string>> setBy;
    public static List<Gift> OwedGifts(string a_data, Row a_row, out string a_not)
    {
        var gifts = new List<Gift>();
        Gifts(a_row.Quest, a_row.Stage, new HashSet<string>(StringComparer.OrdinalIgnoreCase), gifts);
        a_not = null;
        if (gifts.Count == 0) return gifts;
        if (setBy == null) setBy = SetBy(a_data);
        if (a_row.Own) a_not = "each player walks there";
        else if (OWN_QUESTS.Any(e => Is(e, a_row.Quest.Edid))) a_not = "its quest is each game's own";
        else if (!setBy.ContainsKey(a_row.Quest.Edid + " " + a_row.Stage) && !a_row.Quest.Startup().Contains(a_row.Stage)) a_not = "nothing in the game sets it: a jump ahead for testing";
        else if (QUICK_STARTS.Contains(a_row.Quest.Edid + " " + a_row.Stage)) a_not = "a quick start (named)";
        else if (a_row.Quest.Startup().Contains(a_row.Stage) && gifts.Count > 0) a_not = "a start-up stage: run as the quest starts here";
        return gifts;
    }

    // Quick starts: stages that jump ahead for testing (no player sets them) and look like a next quest's start.
    static readonly string[] QUICK_STARTS = { "DA08 1" };
    // The quests that are each game's own whatever their record says (the audit's own list).
    static readonly string[] OWN_QUESTS = { "MQ101", "MQ101DragonAttack", "MQ102A", "MQ102B", "RelationshipMarriage", "BYOHRelationshipAdoption", "VC01", "DialogueTutorial", "C00VilkasTrainingQuest", "JailQuest", "DialogueCidhnaMine", "FreeformCidhnaMineA", "DialogueFollower", "HousePurchase", "BYOHHouseBuilding", "BYOHHouseFalkreath", "BYOHHouseHjaalmarch", "BYOHHousePale", "BYOHHouseBanditAttack2", "BYOHRelationshipAdoptable", "RelationshipMarriageFIN", "DLC1Surgery", "DLC1VampireTutorial", "TutorialAlchemy", "TutorialBlacksmithing", "TutorialEnchanting", "WIAddItem07", "WIAssault02", "WICastMagic03", "WIChangeLocation03", "WIChangeLocation04", "WIGamesHideAndSeek", "WIGamesTag", "WIKill04", "DLC2WE06", "DLC2WE09" };

    // Why a debt of a row's stage is not one a game that drops the stage has to pay, or null: it is (STAGE_OWED). a_all: all
    // of that stage's debts. A quest's: one a session shares, not running from the game's start, set at a stage that does
    // not end it nor lies past its end, by a stage that is no quick start (one that ends other quests, or walks another
    // quest through several stages).
    public static string NotOwed(Row a_row, Debt a_debt, List<Debt> a_all)
    {
        Func<SkyrimFiles.Quest, int, bool> over = (q, s) => s >= 0 && q.Stages.Any(x => (x.Completes || x.Fails) && x.Index <= s);
        if (OWN_QUESTS.Any(e => Is(e, a_row.Quest.Edid))) return "its quest is each game's own";
        if (QUICK_STARTS.Contains(a_row.Quest.Edid + " " + a_row.Stage)) return "a quick start (named)";
        if (a_all.Any(d => d.Quest != null && d.Quest != a_debt.Quest && over(d.Quest, d.Stage))) return "a quick start: it ends another quest";
        foreach (var g in a_all.Where(d => d.Quest != null).GroupBy(d => d.Quest))
            if (g.Select(d => d.Stage < 0 ? (d.Quest.Startup().Count > 0 ? d.Quest.Startup()[0] : -1) : d.Stage).Distinct().Count() > 1) return "a quick start: it walks " + g.Key.Edid + " through several stages";
        if (a_debt.Quest == null) return null;
        if (!Game.Typed(a_debt.Quest)) return "not a quest a session shares";
        if (Game.Radiant(a_debt.Quest)) return "a radiant job: the host's";
        if ((a_debt.Quest.Flags & 0x0001) != 0) return "it runs from the game's start";
        if (over(a_debt.Quest, a_debt.Stage)) return "it ends that quest";
        return null;
    }

    // Every debt of every row, with why it is owed or not: the proof that STAGE_OWED is whole.
    public static string Owed(string a_data)
    {
        var sb = new StringBuilder();
        int owed = 0;
        foreach (var r in Rows(a_data))
        {
            if (r.Clear != null) sb.AppendLine(string.Format("clear {0} {1}: {2}", r.Quest.Edid, r.Stage, r.Clear.Text()));
            var all = Debts(r.Quest, r.Stage);
            foreach (var d in all)
            {
                var not = NotOwed(r, d, all);
                if (not == null) owed++;
                sb.AppendLine(string.Format("{0} {1} {2}: {3} {4}{5}{6}", not == null ? "OWED " : "not  ", r.Quest.Edid, r.Stage, d.Kind, d.Name, d.Stage >= 0 ? " " + d.Stage : "", not == null ? "" : " (" + not + ")"));
            }
            string no;
            foreach (var g in OwedGifts(a_data, r, out no))
            {
                if (no == null) owed++;
                sb.AppendLine(string.Format("{0} {1} {2}: item {3} {4:X8} x{5}{6}{7}", no == null ? "OWED " : "not  ", r.Quest.Edid, r.Stage, g.Name, g.Form, g.Count, g.Instead != 0 ? " for " + g.Instead.ToString("X8") : "", no == null ? "" : " (" + no + ")"));
            }
        }
        foreach (var r in settled) sb.AppendLine(string.Format("no row {0} {1}: its effect needs a stage it is past ({2})", r.Quest.Edid, r.Stage, r.Why));
        foreach (var n in Game.notes) sb.AppendLine(n);
        sb.AppendLine("# owed=" + owed);
        return sb.ToString();
    }

    // Stages whose effect their own quest's stage rules out (Clear): no rows.
    static readonly List<Row> settled = new List<Row>();

    public class Row { public SkyrimFiles.Quest Quest; public int Stage; public string Why; public Given Clear; public bool Own; }

    // The stages a trigger sets when the player walks into it (OnTriggerEnter, a stage written out): "editor ID stage". One
    // that takes all the player carries is each game's own (Row.Own, StageVerdict::kOwn): every player walks there.
    static HashSet<string> WalkedInto()
    {
        var set = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var s in Game.scripts.Values)
        {
            SkyrimFiles.Func f; int stage;
            if (!s.Funcs.TryGetValue("OnTriggerEnter", out f)) continue;
            foreach (var i in f.Code)
            {
                if (i.Op != SkyrimFiles.CALLMETHOD || !(Is(i.Args[0], "SetStage") || Is(i.Args[0], "SetCurrentStageID")) || i.Args.Count <= 3 || !int.TryParse(i.Args[3], out stage)) continue;
                var q = QuestOf(i.Args[1], null);
                if (q != null) set.Add(q.Edid + " " + stage);
            }
        }
        return set;
    }

    // The containers that keep a player's own things for a while: every one a script moves all the player carries into
    // (RemoveAllItems of the player), and every one filled so from a holder a script opens for the player to store things in
    // (OpenInventory: what they put by for the embassy). A container is named by a property's form or by the reference its
    // quest's record forces into an alias. What keeps loot out of the session there: LootRules::Scope::kStash.
    public class Stash { public uint Form; public string Why; }
    // A holder a stage opens for the player (Holder), the stage that moves what lies in it on into a chest of its quest's (Emptied, Chest),
    // the container the same quest puts all the player carries into (Home), and the stage that sends them there: the first that
    // starts a quest about that container (Done).
    public class Lent { public string Quest; public int Opens, Emptied, Done; public uint Holder, Chest, Home; }
    static readonly List<Lent> lent = new List<Lent>();
    public static List<Stash> Stashes(string a_data)
    {
        Game.Load(a_data);
        var opened = new Dictionary<uint, int>();
        lent.Clear();
        var homes = new Dictionary<string, uint>(StringComparer.OrdinalIgnoreCase);
        var found = new SortedDictionary<uint, string>();
        for (int pass = 0; pass < 2; pass++)
            foreach (var s in Game.scripts.Values)
                foreach (var f in s.Funcs.Values)
                {
                    SkyrimFiles.Quest quest;
                    Game.questOfScript.TryGetValue(s.Obj.Name, out quest);
                    var players = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                    var refs = new Dictionary<string, uint>(StringComparer.OrdinalIgnoreCase);
                    Func<string, bool> player = v => players.Contains(v) || PlayerName(v) || PlayerForm(v, quest);
                    Func<string, uint> reference = v =>
                    {
                        uint r;
                        if (refs.TryGetValue(v, out r)) return r;
                        return quest != null && quest.Forms.TryGetValue(Bare(v), out r) && r != quest.Id ? r : 0;
                    };
                    foreach (var i in f.Code)
                    {
                        if (i.Op == SkyrimFiles.CALLSTATIC) { players.Remove(i.Args[2]); refs.Remove(i.Args[2]); if (Is(i.Args[0], "game") && Is(i.Args[1], "GetPlayer")) players.Add(i.Args[2]); continue; }
                        if (i.Op == SkyrimFiles.ASSIGN || i.Op == SkyrimFiles.CAST)
                        {
                            var r = reference(i.Args[1]);
                            if (player(i.Args[1])) players.Add(i.Args[0]); else players.Remove(i.Args[0]);
                            if (r != 0) refs[i.Args[0]] = r; else refs.Remove(i.Args[0]);
                            continue;
                        }
                        if (i.Op != SkyrimFiles.CALLMETHOD) continue;
                        var name = i.Args[0]; var self = i.Args[1]; var dst = i.Args[2];
                        if (GETREF.Any(g => Is(name, g)))
                        {
                            var alias = Bare(self); uint r = 0;
                            if (alias.StartsWith("Alias_", StringComparison.OrdinalIgnoreCase)) alias = alias.Substring(6);
                            if (player(self)) players.Add(dst); else players.Remove(dst);
                            if (quest != null && quest.AliasRefs.TryGetValue(alias, out r)) refs[dst] = r; else refs.Remove(dst);
                            continue;
                        }
                        if (pass == 0 && Is(name, "OpenInventory") && reference(self) != 0) opened[reference(self)] = StageOf(quest, f.Name);
                        if (pass == 1 && Is(name, "RemoveAllItems") && i.Args.Count > 3 && (player(self) || opened.ContainsKey(reference(self))) && !Is(i.Args[3], "None") && !player(i.Args[3]))
                        {
                            var to = reference(i.Args[3]);
                            if (to == 0) throw new Exception(f.Obj + "." + f.Name + " moves all the player carries into a container the scan cannot name: " + i.Args[3]);
                            if (!found.ContainsKey(to)) found[to] = f.Obj + "." + f.Name + ": " + (player(self) ? "all the player carries" : "what they put by in " + reference(self).ToString("X8"));
                            if (quest != null && player(self)) homes[quest.Edid] = to;
                            if (quest != null && !player(self)) lent.Add(new Lent { Quest = quest.Edid, Opens = opened[reference(self)], Emptied = StageOf(quest, f.Name), Holder = reference(self), Chest = to });
                        }
                        players.Remove(dst); refs.Remove(dst);
                    }
                }
        foreach (var l in lent)
        {
            if (l.Opens < 0 || l.Emptied < 0 || !homes.TryGetValue(l.Quest, out l.Home)) throw new Exception(l.Quest + ": " + l.Holder.ToString("X8") + " is lent to the player by no stage, or its quest puts nothing by for them");
            l.Done = SendsTo(Game.byEdid[l.Quest], l.Home);
            if (l.Done < 0) throw new Exception(l.Quest + ": no stage starts a quest about " + l.Home.ToString("X8"));
        }
        return found.Select(k => new Stash { Form = k.Key, Why = k.Value }).ToList();
    }

    static int StageOf(SkyrimFiles.Quest a_quest, string a_function)
    {
        if (a_quest != null) foreach (var kv in a_quest.Fragments.OrderBy(k => k.Key)) if (kv.Value.Any(n => Is(n, a_function))) return kv.Key;
        return -1;
    }

    // The first stage whose fragment sets a stage of another quest that has the container in an alias.
    static int SendsTo(SkyrimFiles.Quest a_quest, uint a_container)
    {
        Game.Script script; SkyrimFiles.Func f;
        if (!Game.scripts.TryGetValue(a_quest.FragmentScript, out script)) return -1;
        foreach (var kv in a_quest.Fragments.OrderBy(k => k.Key))
            foreach (var name in kv.Value)
            {
                if (!script.Funcs.TryGetValue(name, out f)) continue;
                foreach (var i in f.Code)
                {
                    if (i.Op != SkyrimFiles.CALLMETHOD || !(Is(i.Args[0], "SetStage") || Is(i.Args[0], "SetCurrentStageID"))) continue;
                    var q = QuestOf(i.Args[1], a_quest);
                    if (q != null && q != a_quest && q.AliasRefs.Values.Contains(a_container)) return kv.Key;
                }
            }
        return -1;
    }

    // src/game/StashRows.h: those containers (ASCII, LF).
    public static string StashHeader(string a_data)
    {
        var all = Stashes(a_data);
        var sb = new StringBuilder();
        sb.Append("#pragma once\n\n#include <array>\n#include <cstdint>\n\n");
        sb.Append("// Written by tools/questscan.ps1 -Write from the game's own files; do not edit by hand, run it again. The containers\n");
        sb.Append("// that keep a player's own things for a while: every one a script moves all the player carries into, or what they put by\n");
        sb.Append("// in a holder it opened for them (tools/questscan.cs, Stashes). Of Skyrim.esm, whose IDs are the same in every game. What\n");
        sb.Append("// the engine takes to a jail is read from the factions' crime data instead (LootSync).\n");
        sb.Append("namespace LootRules\n{\n\tinline constexpr std::array<std::uint32_t, " + all.Count + "> STASHES{ {\n");
        foreach (var s in all)
        {
            if (s.Form >> 24 != 0) throw new Exception(s.Form.ToString("X8") + ": a container of an add-on, which the rows cannot name");
            sb.Append(string.Format("\t\t0x{0:X8},  // {1}\n", s.Form, s.Why));
        }
        sb.Append("\t} };\n\n");
        sb.Append("\t// A holder a stage opens for the player to put things by in, the stage that moves them on into a chest they come to, and, for\n");
        sb.Append("\t// what is put in after that: the container the same quest puts all the player carries into, and the stage that sends them there\n");
        sb.Append("\t// (src/game/PutByRules.h).\n");
        sb.Append("\tstruct Lent\n\t{\n\t\tconst char*   quest;\n\t\tstd::uint16_t opens, emptied, done;\n\t\tstd::uint32_t holder, chest, home;\n\t};\n");
        sb.Append("\tinline constexpr std::array<Lent, " + lent.Count + "> LENT{ {\n");
        foreach (var l in lent.OrderBy(x => x.Holder))
        {
            if (l.Holder >> 24 != 0 || l.Chest >> 24 != 0 || l.Home >> 24 != 0) throw new Exception(l.Holder.ToString("X8") + ": a holder of an add-on, which the rows cannot name");
            sb.Append(string.Format("\t\t{{ \"{0}\", {1}, {2}, {3}, 0x{4:X8}, 0x{5:X8}, 0x{6:X8} }},\n", l.Quest, l.Opens, l.Emptied, l.Done, l.Holder, l.Chest, l.Home));
        }
        sb.Append("\t} };\n}\n");
        return sb.ToString();
    }

    static readonly string[] SELF = { "SetRace", "RemoveSpell", "RemoveShout", "RemovePerk" };
    // What a function's own code does to what the player is (a parameter may be the player), or null.
    static string Self(List<SkyrimFiles.Instr> a_code, SkyrimFiles.Func a_f, SkyrimFiles.Quest a_quest, bool a_raceOnly)
    {
        var players = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        Func<string, bool> player = v => players.Contains(v) || PlayerName(v) || PlayerForm(v, a_quest) || a_f.Params.Contains(v, StringComparer.OrdinalIgnoreCase);
        foreach (var i in a_code)
        {
            if (i.Op == SkyrimFiles.CALLSTATIC && Is(i.Args[0], "game") && Is(i.Args[1], "GetPlayer")) { players.Add(i.Args[2]); continue; }
            if (i.Op == SkyrimFiles.ASSIGN || i.Op == SkyrimFiles.CAST) { if (player(i.Args[1])) players.Add(i.Args[0]); else players.Remove(i.Args[0]); continue; }
            if (i.Op != SkyrimFiles.CALLMETHOD) continue;
            if ((a_raceOnly ? Is(i.Args[0], "SetRace") : SELF.Any(n => Is(n, i.Args[0]))) && player(i.Args[1])) return i.Args[0];
            players.Remove(i.Args[2]);
        }
        return null;
    }

    // The scripts that make the player another kind of being (one of their functions sets the player's race: a vampire
    // made, cured), and which of their functions the stages of quests a session may share call from outside: each that
    // sets the race or takes a spell, a shout or a perk, itself or through what it calls. "script.function" to the stages.
    public static SortedDictionary<string, SortedSet<string>> CharacterCalls(string a_data)
    {
        Game.Load(a_data);
        var beings = new Dictionary<string, bool>(StringComparer.OrdinalIgnoreCase);
        Func<string, bool> being = s =>
        {
            bool known; Game.Script sc; SkyrimFiles.Quest q;
            if (beings.TryGetValue(s, out known)) return known;
            Game.questOfScript.TryGetValue(s, out q);
            return beings[s] = Game.scripts.TryGetValue(s, out sc) && sc.Funcs.Values.Any(f => new Walk { Direct = (c, g, z) => Self(c, g, z, true), OwnOnly = true }.Function(f, null, q, new HashSet<string>()) != null);
        };
        var found = new SortedDictionary<string, SortedSet<string>>(StringComparer.Ordinal);
        foreach (var quest in Game.quests.Values.Where(q => Game.Typed(q) && !OWN_QUESTS.Any(e => Is(e, q.Edid))))
            foreach (var stage in quest.Stages.Select(s => s.Index).Distinct())
            {
                var walk = new Walk { Direct = (c, f, z) => null };
                walk.Call = (f, i, z, o) =>
                {
                    if (i.Op != SkyrimFiles.CALLMETHOD) return;
                    var type = TypeOf(f, i.Args[1]); string owner;
                    if (type == null || Is(type, f.Obj) || (z != null && (Is(type, z.FragmentScript) || z.Scripts.Any(s => Is(s, type)))) || !being(type)) return;
                    var g = Find(type, i.Args[0], out owner); SkyrimFiles.Quest gq;
                    if (g == null) return;
                    Game.questOfScript.TryGetValue(owner, out gq);
                    if (new Walk { Direct = (c, h, y) => Self(c, h, y, false) }.Function(g, null, gq, new HashSet<string>()) == null) return;
                    var key = Game.scripts[owner].Obj.Name + "." + g.Name; SortedSet<string> at;
                    if (!found.TryGetValue(key, out at)) found[key] = at = new SortedSet<string>(StringComparer.Ordinal);
                    at.Add(quest.Edid + " " + stage);
                };
                walk.Stage(quest, stage);
            }
        return found;
    }

    // src/game/CharacterCalls.h: those functions (ASCII, LF).
    public static string CharacterHeader(string a_data)
    {
        var all = CharacterCalls(a_data);
        var sb = new StringBuilder();
        sb.Append("#pragma once\n\n#include <array>\n#include <string_view>\n\n");
        sb.Append("// Written by tools/questscan.ps1 -Write from the game's own files; do not edit by hand, run it again. The functions of\n");
        sb.Append("// scripts that make the player another kind of being (they set the player's race) which a stage of a quest a session may\n");
        sb.Append("// share calls (tools/questscan.cs, CharacterCalls), each with those stages. Not run for a stage another player set: who\n");
        sb.Append("// becomes a vampire is the player who chose it (Keeps).\n");
        sb.Append("namespace KeepRules\n{\n\tstruct CharacterCall\n\t{\n\t\tstd::string_view script;\n\t\tstd::string_view function;\n\t};\n\n");
        sb.Append("\tinline constexpr std::array<CharacterCall, " + all.Count + "> CHARACTER_CALLS{ {\n");
        foreach (var row in all) sb.Append(string.Format("\t\t{{ \"{0}\", \"{1}\" }},  // {2}\n", row.Key.Split('.')[0], row.Key.Split('.')[1], string.Join(", ", row.Value.ToArray())));
        sb.Append("\t} };\n}\n");
        return sb.ToString();
    }

    // Every stage of a quest a session could share (Game.Typed) that moves the player, sorted by editor ID (any case)
    // and stage: the order src/game/StageRows.h keeps.
    public static List<Row> Rows(string a_data)
    {
        Game.Load(a_data);
        settled.Clear();
        var walked = WalkedInto();
        var rows = new List<Row>();
        foreach (var q in Game.quests.Values)
        {
            if (!Game.Typed(q)) continue;
            foreach (var st in q.Stages.Select(s => s.Index).Concat(q.Fragments.Keys).Distinct())
            {
                var why = moves.Stage(q, st);
                if (why == null) continue;
                var row = new Row { Quest = q, Stage = st, Why = why, Clear = Clear(q, st), Own = Effect(why) == "kItems" && walked.Contains(q.Edid + " " + st) };
                // its fragment runs with its quest at this stage: a condition on that quest which this stage meets always holds
                (row.Clear != null && row.Clear.Quest == q && row.Clear.Stage <= st ? settled : rows).Add(row);
            }
        }
        rows.Sort((a, b) =>
        {
            int c = string.Compare(a.Quest.Edid, b.Quest.Edid, StringComparison.OrdinalIgnoreCase);
            return c != 0 ? c : a.Stage.CompareTo(b.Stage);
        });
        return rows;
    }

    public static string Run(string a_data)
    {
        var sb = new StringBuilder();
        foreach (var r in Rows(a_data))
            sb.AppendLine(string.Format("{0:X8} {1,-34} {2,5}  {3}", r.Quest.Id, r.Quest.Edid, r.Stage, r.Why));
        foreach (var n in Game.notes) sb.AppendLine(n);
        sb.AppendLine(string.Format("# quests={0} typed={1} scripts={2}", Game.quests.Count, Game.quests.Values.Count(Game.Typed), Game.scripts.Count));
        return sb.ToString();
    }

    // An image space modifier as the scan sees it, for -Dump.
    public static string Describe(SkyrimFiles.Imod a_m)
    {
        return string.Format("(image space {0}: {1})", a_m.Edid, a_m.Animatable && a_m.Duration > 0 ? "plays " + a_m.Duration.ToString("0.##", System.Globalization.CultureInfo.InvariantCulture) + " s and ends" : "stays on until taken off");
    }

    // One quest's stage fragments, disassembled (each stage's functions), with what the quest's record says and what each
    // image space property does: for checking a row by hand. An image space's editor ID gives what it does alone.
    public static string Dump(string a_data, string a_edid)
    {
        Game.Load(a_data);
        SkyrimFiles.Quest q;
        SkyrimFiles.Imod im;
        Game.Script any;
        if (!Game.byEdid.TryGetValue(a_edid, out q) && Game.scripts.TryGetValue(a_edid, out any))
        {
            // a script by name (a topic info's fragment, TIF__<info>): its functions, disassembled
            var all = new StringBuilder();
            all.AppendLine(string.Format("# script {0} extends {1}", any.Obj.Name, any.Obj.Parent));
            foreach (var kv in any.Funcs.OrderBy(k => k.Key, StringComparer.OrdinalIgnoreCase))
            {
                all.AppendLine(kv.Key + ":");
                foreach (var i in kv.Value.Code) all.AppendLine("    " + SkyrimFiles.Text(i));
            }
            return all.ToString();
        }
        if (q == null) return Game.imodByEdid.TryGetValue(a_edid, out im) ? string.Format("# {0:X8} {1}", im.Id, Describe(im)) : "# no quest, script or image space " + a_edid;
        var sb = new StringBuilder();
        sb.AppendLine(string.Format("# {0} {1:X8} type={2} flags={3:X4} event={4} file={5} fragments={6} scripts={7}", q.Edid, q.Id, q.Type, q.Flags, q.Event, SkyrimFiles.MASTERS[q.File], q.FragmentScript, string.Join(",", q.Scripts.ToArray())));
        foreach (var st in q.Stages)
            sb.AppendLine(string.Format("# stage {0} flags={1:X2}{2}{3}", st.Index, st.Flags, st.Completes ? " completes" : "", st.Fails ? " fails" : ""));
        foreach (var kv in q.Forms)
        {
            SkyrimFiles.Imod m;
            sb.AppendLine(string.Format("# property {0} = {1:X8}{2}", kv.Key, kv.Value, Game.imods.TryGetValue(kv.Value, out m) ? " " + Describe(m) : ""));
        }
        Game.Script script;
        if (!Game.scripts.TryGetValue(q.FragmentScript, out script)) return sb.ToString();
        foreach (var kv in q.Fragments.OrderBy(k => k.Key))
            foreach (var name in kv.Value)
            {
                SkyrimFiles.Func f;
                if (!script.Funcs.TryGetValue(name, out f)) continue;
                sb.AppendLine("stage " + kv.Key + ": " + name);
                foreach (var i in f.Code) sb.AppendLine("    " + SkyrimFiles.Text(i));
            }
        return sb.ToString();
    }

    // ---- stage order: does a quest ever go back to a lower stage? --------------------------------------------------

    // The stages of its own quest a function sets with a literal (SetStage, SetCurrentStageID on self or kmyQuest), itself
    // or through a function of its own quest's scripts it calls that way, a few calls deep.
    static void OwnStagesSet(SkyrimFiles.Func f, SkyrimFiles.Quest a_quest, int a_depth, HashSet<string> a_seen, List<KeyValuePair<int, string>> a_into)
    {
        if (a_depth > 4 || !a_seen.Add(f.Obj + "." + f.State + "." + f.Name)) return;
        var own = OwnVars(f);
        var code = Reachable(f, null);
        for (int n = 0; n < code.Count; n++)
        {
            var i = code[n];
            if (i.Op != SkyrimFiles.CALLMETHOD && i.Op != SkyrimFiles.CALLPARENT) continue;
            bool mine = i.Op == SkyrimFiles.CALLPARENT || QuestAt(code, n, i.Args[1], a_quest, own) == a_quest;
            if (!mine) continue;
            int s;
            if (i.Op == SkyrimFiles.CALLMETHOD && (Is(i.Args[0], "SetStage") || Is(i.Args[0], "SetCurrentStageID")))
            {
                if (i.Args.Count > 3 && int.TryParse(i.Args[3], out s)) a_into.Add(new KeyValuePair<int, string>(s, f.Obj + "." + f.Name));
                continue;
            }
            string type, name;
            if (i.Op == SkyrimFiles.CALLPARENT) { Game.Script sc; type = Game.scripts.TryGetValue(f.Obj, out sc) ? sc.Obj.Parent : null; name = i.Args[0]; }
            else { type = TypeOf(f, i.Args[1]); name = i.Args[0]; }
            if (type == null) continue;
            string owner;
            var g = Find(type, name, out owner);
            if (g != null) OwnStagesSet(g, a_quest, a_depth + 1, a_seen, a_into);
        }
    }

    // Every quest a session could share (Game.Typed) whose stage fragment sets a lower stage of its own quest (the rules
    // take a higher stage for a later one: QuestRules' kPassed, Apart, QuestBook::Reached), and those whose record
    // allows a stage to be set again (DNAM 0x0008).
    public static string Order(string a_data)
    {
        Game.Load(a_data);
        var sb = new StringBuilder();
        int typed = 0, back = 0, repeat = 0, sets = 0;
        foreach (var q in Game.quests.Values.Where(Game.Typed).OrderBy(x => x.Edid, StringComparer.OrdinalIgnoreCase))
        {
            ++typed;
            if ((q.Flags & 0x0008) != 0) { ++repeat; sb.AppendLine(string.Format("repeat {0:X8} {1} (type {2}{3})", q.Id, q.Edid, q.Type, Game.Radiant(q) ? ", radiant" : "")); }
            Game.Script script;
            if (!Game.scripts.TryGetValue(q.FragmentScript, out script)) continue;
            foreach (var kv in q.Fragments.OrderBy(k => k.Key))
                foreach (var name in kv.Value)
                {
                    SkyrimFiles.Func f;
                    if (!script.Funcs.TryGetValue(name, out f)) continue;
                    var set = new List<KeyValuePair<int, string>>();
                    OwnStagesSet(f, q, 0, new HashSet<string>(), set);
                    sets += set.Count;
                    foreach (var s in set.Where(s => s.Key < kv.Key))
                    {
                        ++back;
                        sb.AppendLine(string.Format("back   {0:X8} {1} {2} -> {3} ({4})", q.Id, q.Edid, kv.Key, s.Key, s.Value));
                    }
                }
        }
        sb.AppendLine(string.Format("# typed={0} ownStageSets={1} back={2} repeatFlag={3}", typed, sets, back, repeat));
        return sb.ToString();
    }

    // ---- choices kept in script variables ---------------------------------------------------------------------------

    // Every quest a session may share whose script property is written by a dialogue line's or a scene's fragment
    // (TIF__, SF_ scripts: they run only in the game whose player talks or watches, unlike a stage's fragment) and read
    // by the quest's stage fragments or its own scripts: a choice the quest keeps in a variable and branches on later.
    // Also each GlobalVariable those fragments set (by the property's name: the forms are in the dialogue records).
    public static string Choices(string a_data)
    {
        Game.Load(a_data);
        var writes = new Dictionary<string, Dictionary<string, HashSet<string>>>(StringComparer.OrdinalIgnoreCase);  // quest -> property -> writers
        var globals = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        int fragments = 0;
        foreach (var script in Game.scripts.Values)
        {
            var name = script.Obj.Name;
            bool tif = name.StartsWith("TIF__", StringComparison.OrdinalIgnoreCase), scene = name.StartsWith("SF_", StringComparison.OrdinalIgnoreCase);
            if (!tif && !scene) continue;
            ++fragments;
            foreach (var f in script.Funcs.Values)
                foreach (var i in f.Code)
                {
                    if (i.Op == 29 && i.Args.Count >= 2)  // propset name object value
                    {
                        var type = TypeOf(f, i.Args[1]);
                        SkyrimFiles.Quest q;
                        if (type == null || !Game.questOfScript.TryGetValue(type, out q) || !Game.Typed(q)) continue;
                        Dictionary<string, HashSet<string>> props;
                        if (!writes.TryGetValue(q.Edid, out props)) writes[q.Edid] = props = new Dictionary<string, HashSet<string>>(StringComparer.OrdinalIgnoreCase);
                        HashSet<string> who;
                        if (!props.TryGetValue(i.Args[0], out who)) props[i.Args[0]] = who = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                        who.Add(name);
                    }
                    else if (i.Op == SkyrimFiles.CALLMETHOD && (Is(i.Args[0], "SetValue") || Is(i.Args[0], "SetValueInt") || Is(i.Args[0], "Mod")) &&
                             string.Equals(TypeOf(f, i.Args[1]), "GlobalVariable", StringComparison.OrdinalIgnoreCase))
                    {
                        int n;
                        globals.TryGetValue(i.Args[1], out n);
                        globals[i.Args[1]] = n + 1;
                    }
                }
        }
        var sb = new StringBuilder();
        int quests = 0, read = 0;
        foreach (var kv in writes.OrderBy(k => k.Key, StringComparer.OrdinalIgnoreCase))
        {
            var q = Game.byEdid[kv.Key];
            ++quests;
            foreach (var p in kv.Value.OrderBy(k => k.Key, StringComparer.OrdinalIgnoreCase))
            {
                // read: a propget of it in the quest's stage fragments, or its auto property's variable in the quest's scripts
                bool isRead = false;
                foreach (var sname in q.Scripts.Concat(new[] { q.FragmentScript }).Distinct(StringComparer.OrdinalIgnoreCase))
                {
                    Game.Script sc;
                    if (!Game.scripts.TryGetValue(sname, out sc)) continue;
                    foreach (var f in sc.Funcs.Values)
                        if (f.Code.Any(i => (i.Op == 28 && Is(i.Args[0], p.Key)) || i.Args.Any(a => Is(a, "::" + p.Key + "_var"))))
                        { isRead = true; break; }
                    if (isRead) break;
                }
                if (isRead) ++read;
                sb.AppendLine(string.Format("{0} {1:X8} {2}.{3} written by {4}{5}", isRead ? "branch" : "kept  ", q.Id, q.Edid, p.Key,
                    string.Join(",", p.Value.OrderBy(x => x).Take(4).ToArray()), p.Value.Count > 4 ? " (+" + (p.Value.Count - 4) + ")" : ""));
            }
        }
        foreach (var g in globals.OrderBy(k => k.Key, StringComparer.OrdinalIgnoreCase)) sb.AppendLine(string.Format("global {0} set by {1} fragments", g.Key, g.Value));
        sb.AppendLine(string.Format("# dialogue and scene fragment scripts={0} quests={1} properties={2} read by the quest={3} globals={4}", fragments, quests,
            writes.Values.Sum(v => v.Count), read, globals.Count));
        return sb.ToString();
    }

    // ---- rewards a conversation gives (docs/DESIGN.md, "Rewards"; tools/rig/steps/rewards.sh) -----------------------

    // ---- things an object gives that a later quest needs (docs/DESIGN.md, "What a friend's stage never takes") --------
    // An object's script (not a stage's, a talk's or a scene's fragment) puts what an alias of its quest holds on the
    // player as they use it. A game that has that quest made here as the session's past never used it, and past the
    // quest's end it gives nothing any more. Such a thing matters after it when using it sets a stage of another quest:
    // the item's own script, followed through the calls it makes. Those are the rows of src/game/HandedRows.h.
    public class Handing
    {
        public string Script; public SkyrimFiles.Quest Quest; public int Alias; public string AliasName = "?"; public uint Item; public string ItemName = "?";
        public SortedDictionary<string, int> Needs = new SortedDictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        public int Ends { get { var e = Quest.Stages.Where(s => s.Completes || s.Fails).Select(s => s.Index).ToList(); return e.Count > 0 ? e.Min() : -1; } }
        public bool Row { get { return Game.Typed(Quest) && !Game.Radiant(Quest) && Ends >= 0 && Item != 0 && Needs.Count > 0; } }
    }

    static bool FragmentScript(string a_name) { return System.Text.RegularExpressions.Regex.IsMatch(a_name, "^((DLC1|DLC2|BYOH)_)?(QF|TIF|SF|PF)_", System.Text.RegularExpressions.RegexOptions.IgnoreCase); }

    // The stages of other quests a script's function sets, itself or through what it calls on itself and on its properties.
    // The one form a script's property holds wherever it is attached (a reference has its base's), 0 when they differ.
    static readonly Dictionary<string, uint> heldForms = new Dictionary<string, uint>(StringComparer.OrdinalIgnoreCase);

    // The scripts held with a whole number and a form among their properties, by name: a "set this stage" box or lever.
    static readonly Dictionary<string, List<SkyrimFiles.Held>> numbered = new Dictionary<string, List<SkyrimFiles.Held>>(StringComparer.OrdinalIgnoreCase);

    // The quests that hold a script, themselves or on an alias: what GetOwningQuest answers there.
    static readonly Dictionary<string, HashSet<uint>> owners = new Dictionary<string, HashSet<uint>>(StringComparer.OrdinalIgnoreCase);

    static void Uses(string a_type, SkyrimFiles.Func f, Dictionary<string, KeyValuePair<uint, int>> a_props, int a_depth, HashSet<string> a_seen, SkyrimFiles.Quest a_giver, SortedDictionary<string, int> a_into)
    {
        if (a_depth > 5 || !a_seen.Add(f.Obj + "." + f.Name + "." + f.State)) return;
        Func<string, uint> form = v => { KeyValuePair<uint, int> p; uint one; return a_props != null ? a_props.TryGetValue(Bare(v), out p) ? p.Key : 0 : heldForms.TryGetValue(a_type + "." + Bare(v), out one) ? one : 0; };
        foreach (var i in f.Code.Where(c => c.Op == SkyrimFiles.CALLMETHOD))
        {
            SkyrimFiles.Quest q; int stage;
            if (Is(i.Args[0], "SetStage"))
            {
                if (i.Args[1].StartsWith("::") && Game.quests.TryGetValue(form(i.Args[1]), out q) && q != a_giver && Game.Typed(q) && int.TryParse(i.Args[3], out stage) && (!a_into.ContainsKey(q.Edid) || a_into[q.Edid] > stage)) a_into[q.Edid] = stage;
                continue;
            }
            var type = TypeOf(f, i.Args[1]);
            if (type == null || !Game.scripts.ContainsKey(type)) continue;
            bool own = Is(i.Args[1], "self");
            foreach (var next in Game.allFuncs.Where(x => Is(x.Obj, type) && Is(x.Name, i.Args[0])).ToList()) Uses(type, next, own ? a_props : null, a_depth + 1, a_seen, a_giver, a_into);
        }
    }

    public static List<Handing> Handings(string a_data)
    {
        Game.Load(a_data);
        // the scripts that do it, each with the alias properties it gives from
        var gives = new Dictionary<string, HashSet<string>>(StringComparer.OrdinalIgnoreCase);
        foreach (var f in Game.allFuncs)
        {
            if (FragmentScript(f.Obj)) continue;
            var players = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            var from = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (var i in f.Code)
            {
                if (i.Op == SkyrimFiles.CALLSTATIC) { players.Remove(i.Args[2]); from.Remove(i.Args[2]); if (Is(i.Args[0], "game") && Is(i.Args[1], "GetPlayer")) players.Add(i.Args[2]); continue; }
                if (i.Op == SkyrimFiles.ASSIGN || i.Op == SkyrimFiles.CAST)
                {
                    string a;
                    if (players.Contains(i.Args[1]) || PlayerName(i.Args[1])) players.Add(i.Args[0]); else players.Remove(i.Args[0]);
                    if (from.TryGetValue(i.Args[1], out a)) from[i.Args[0]] = a; else from.Remove(i.Args[0]);
                    continue;
                }
                if (i.Op != SkyrimFiles.CALLMETHOD) continue;
                if (GETREF.Any(g => Is(i.Args[0], g))) { players.Remove(i.Args[2]); if (i.Args[1].StartsWith("::") && !PlayerName(i.Args[1])) from[i.Args[2]] = Bare(i.Args[1]); else from.Remove(i.Args[2]); continue; }
                string alias;
                if (Is(i.Args[0], "AddItem") && i.Args.Count > 3 && (players.Contains(i.Args[1]) || PlayerName(i.Args[1])) && from.TryGetValue(i.Args[3], out alias))
                {
                    HashSet<string> set;
                    if (!gives.TryGetValue(f.Obj, out set)) gives[f.Obj] = set = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                    set.Add(alias);
                }
            }
        }
        // where those scripts are, whose alias each names
        var all = new Dictionary<string, Handing>(StringComparer.OrdinalIgnoreCase);
        var items = new Dictionary<uint, List<SkyrimFiles.Held>>();
        var names = new Dictionary<uint, string>();
        var aliases = new Dictionary<string, KeyValuePair<string, uint>>();  // "quest alias": its name, the item made for it or the reference forced into it
        var bases = new Dictionary<uint, uint>();
        Action<string, uint, byte[], int, int, Func<uint, uint>> look = (type, id, body, at, size, global) =>
        {
            var held = SkyrimFiles.HeldBy(type, body, at, size, global);
            foreach (var h in held)
            {
                HashSet<string> set; HashSet<uint> owned;
                if (type == "QUST") { if (!owners.TryGetValue(h.Script, out owned)) owners[h.Script] = owned = new HashSet<uint>(); owned.Add(id); }
                if (h.Ints.Count > 0 && h.Props.Count > 0)
                {
                    List<SkyrimFiles.Held> with;
                    if (!numbered.TryGetValue(h.Script, out with)) numbered[h.Script] = with = new List<SkyrimFiles.Held>();
                    with.Add(h);
                }
                foreach (var p in h.Props)
                {
                    uint had; var key = h.Script + "." + p.Key;
                    heldForms[key] = !heldForms.TryGetValue(key, out had) || had == p.Value.Key ? p.Value.Key : 0;
                }
                if (!gives.TryGetValue(h.Script, out set)) continue;
                foreach (var p in set)
                {
                    KeyValuePair<uint, int> to; SkyrimFiles.Quest q;
                    if (!h.Props.TryGetValue(p, out to) || to.Value < 0 || !Game.quests.TryGetValue(to.Key, out q)) continue;
                    all[h.Script + " " + q.Edid + " " + to.Value] = new Handing { Script = h.Script, Quest = q, Alias = to.Value };
                }
            }
            if (ITEM_TYPES.Contains(type)) items[id] = held;
            string edid = "", alias = ""; int num = -1;
            for (int s = at; s + 6 <= at + size;)
            {
                var st = Encoding.ASCII.GetString(body, s, 4); int ss = BitConverter.ToUInt16(body, s + 4);
                if (st == "XXXX") { s += 10 + (int)BitConverter.ToUInt32(body, s + 6) + 6; continue; }
                if (st == "EDID") edid = Encoding.ASCII.GetString(body, s + 6, Math.Max(0, ss - 1));
                else if (type == "QUST" && st == "ALST") { num = BitConverter.ToInt32(body, s + 6); alias = ""; }
                else if (type == "QUST" && st == "ALID") alias = Encoding.ASCII.GetString(body, s + 6, Math.Max(0, ss - 1));
                else if (type == "QUST" && (st == "ALCO" || st == "ALFR") && num >= 0) aliases[id + " " + num] = new KeyValuePair<string, uint>(alias, global(BitConverter.ToUInt32(body, s + 6)));
                else if (st == "ALLS") num = -1;
                else if (type == "REFR" && st == "NAME" && ss >= 4) bases[id] = global(BitConverter.ToUInt32(body, s + 6));
                s += 6 + ss;
            }
            if (ITEM_TYPES.Contains(type)) names[id] = edid;
        };
        var types = new[] { "QUST", "ACTI", "CONT", "FURN", "DOOR", "FLOR", "CELL", "WRLD" }.Concat(ITEM_TYPES).Distinct().ToArray();
        for (int file = 0; file < SkyrimFiles.MASTERS.Length; file++)
        {
            var path = Path.Combine(a_data, SkyrimFiles.MASTERS[file]);
            if (File.Exists(path)) foreach (var t in types) SkyrimFiles.Group(path, file, t, look);
        }
        foreach (var h in all.Values)
        {
            KeyValuePair<string, uint> a; uint b; List<SkyrimFiles.Held> held;
            if (!aliases.TryGetValue(h.Quest.Id + " " + h.Alias, out a)) continue;
            h.AliasName = a.Key;
            h.Item = names.ContainsKey(a.Value) ? a.Value : bases.TryGetValue(a.Value, out b) ? b : 0;
            if (h.Item == 0) continue;
            names.TryGetValue(h.Item, out h.ItemName);
            if (!items.TryGetValue(h.Item, out held)) continue;
            foreach (var s in held)
                foreach (var f in Game.allFuncs.Where(x => Is(x.Obj, s.Script)).ToList()) Uses(s.Script, f, s.Props, 0, new HashSet<string>(StringComparer.OrdinalIgnoreCase), h.Quest, h.Needs);
        }
        return all.Values.OrderBy(h => h.Quest.Edid, StringComparer.OrdinalIgnoreCase).ThenBy(h => h.Alias).ThenBy(h => h.Script, StringComparer.OrdinalIgnoreCase).ToList();
    }

    // -Handed: every one, with why it is a row or not.
    public static string Handed(string a_data)
    {
        var all = Handings(a_data);
        var sb = new StringBuilder();
        foreach (var h in all)
            sb.Append(string.Format("{0} {1} alias {2} ({3}) {4:X8} {5} by {6}{7}\n", h.Row ? "row " : "    ", h.Quest.Edid, h.Alias, h.AliasName, h.Item, h.ItemName, h.Script,
                h.Needs.Count > 0 ? ": its use sets " + string.Join(", ", h.Needs.Select(n => n.Key + " " + n.Value).ToArray()) : ""));
        sb.Append("# " + all.Count + " things an object gives from an alias; " + all.Count(h => h.Row) + " that another quest needs after it\n");
        return sb.ToString();
    }

    // src/game/HandedRows.h (ASCII, LF).
    public static string HandedHeader(string a_data)
    {
        var rows = Handings(a_data).Where(h => h.Row).SelectMany(h => h.Needs.Select(n => string.Format("\t\t{{ \"{0}\", {1}, {2}, \"{3}\", {4} }},  // {5}: {6} ({7})\n", h.Quest.Edid, h.Ends, h.Alias, n.Key, n.Value, h.ItemName, h.Script, h.AliasName))).Distinct().ToList();
        var sb = new StringBuilder();
        sb.Append("#pragma once\n\n#include \"StageRule.h\"\n\n#include <array>\n\n");
        sb.Append("// Written by tools/questscan.ps1 -Write from the game's own files; do not edit by hand, run it again (-Handed lists every\n");
        sb.Append("// candidate). Each row is a thing an object's own script gives the player who uses it, out of an alias of its quest, and\n");
        sb.Append("// that a later quest cannot go on without: using the thing sets that quest's stage (StageRule.h, HandedThing).\n");
        sb.Append("namespace QuestRules\n{\n\tinline constexpr std::array<HandedThing, " + rows.Count + "> HANDED_THINGS{ {\n");
        foreach (var r in rows) sb.Append(r);
        sb.Append("\t} };\n}\n");
        return sb.ToString();
    }

    // ---- what the quests' scripts give and take (-Items) -------------------------------------------------------------

    // Where a variable's value comes from, at a_at in a function's code: "alias NAME" (a reference an alias holds), "NAME"
    // (a property), "?" (known at run time only), with the form it holds when the scan knows it. "player" for the player.
    class From { public string Alias = ""; public string Name = "?"; public uint Form; public bool Player; }
    static From Whence(List<SkyrimFiles.Instr> a_code, int a_at, string a_var, SkyrimFiles.Func f, SkyrimFiles.Quest a_quest, HashSet<string> a_own, int a_depth = 0)
    {
        uint form;
        if (PlayerName(a_var) || PlayerForm(a_var, a_quest)) return new From { Player = true, Name = "player" };
        int n = a_at - 1;
        while (n >= 0 && !Is(Written(a_code[n]), a_var)) n--;
        if (n < 0 || a_depth > 12)
        {
            var bare = Bare(a_var);
            if (a_quest != null && a_quest.Forms.TryGetValue(bare, out form)) return new From { Name = bare, Form = form };
            if (heldForms.TryGetValue(f.Obj + "." + bare, out form)) return new From { Name = bare, Form = form };
            return new From { Name = bare };
        }
        var i = a_code[n];
        if (i.Op == SkyrimFiles.CALLSTATIC) return Is(i.Args[0], "game") && Is(i.Args[1], "GetPlayer") ? new From { Player = true, Name = "player" } : new From { Name = i.Args[1] + "()" };
        if (i.Op == SkyrimFiles.CALLMETHOD)
        {
            if (!GETREF.Any(g => Is(i.Args[0], g))) return new From { Name = i.Args[0] + "()" };
            var of = i.Args[1];
            var alias = Is(of, "self") ? "self" : Bare(of);
            for (int k = n - 1; k >= 0; k--) if (Is(Written(a_code[k]), of)) { if (a_code[k].Op == SkyrimFiles.PROPGET) alias = Bare(a_code[k].Args[0]); else if (a_code[k].Op == SkyrimFiles.ASSIGN || a_code[k].Op == SkyrimFiles.CAST) alias = Bare(a_code[k].Args[1]); break; }
            if (PlayerName(alias)) return new From { Player = true, Name = "player" };
            return new From { Alias = alias, Name = "alias " + alias };
        }
        if (i.Op == SkyrimFiles.PROPGET)
        {
            var owner = Is(i.Args[1], "self") ? a_quest : QuestAt(a_code, n, i.Args[1], a_quest, a_own);
            var bare = Bare(i.Args[0]);
            if (owner == null) { var type = TypeOf(f, i.Args[1]); if (type != null) Game.questOfScript.TryGetValue(type, out owner); }
            if (PlayerForm(i.Args[0], owner)) return new From { Player = true, Name = "player" };
            return new From { Name = bare, Form = owner != null && owner.Forms.TryGetValue(bare, out form) ? form : 0 };
        }
        if (i.Op == SkyrimFiles.ASSIGN || i.Op == SkyrimFiles.CAST) return Whence(a_code, n, i.Args[1], f, a_quest, a_own, a_depth + 1);
        return new From { Name = "?" };
    }

    static readonly string[] ITEM_CALLS = { "AddItem", "RemoveItem", "RemoveAllItems", "AddPerk", "AddSpell", "RemoveSpell", "AddShout", "ModActorValue", "EquipItem" };

    // What one call gives our player or takes from them, "" when it does neither.
    static string ItemCall(SkyrimFiles.Func f, SkyrimFiles.Instr i, SkyrimFiles.Quest a_quest, Func<uint, string> a_name)
    {
        if (i.Op != SkyrimFiles.CALLMETHOD || !ITEM_CALLS.Any(c => Is(c, i.Args[0]))) return "";
        int at = f.Code.IndexOf(i);
        var own = OwnVars(f);
        var self = Whence(f.Code, at, i.Args[1], f, a_quest, own);
        bool toPlayer = i.Args.Count > 6 && Is(i.Args[0], "RemoveItem") && Whence(f.Code, at, i.Args[6], f, a_quest, own).Player;
        if (!self.Player && !toPlayer) return "";
        var what = i.Args.Count > 3 ? Whence(f.Code, at, i.Args[3], f, a_quest, own) : new From { Name = "" };
        return (toPlayer ? "HandsOver" : i.Args[0]) + " " + what.Name + (what.Form != 0 ? string.Format(" {0:X8} {1}", what.Form, a_name(what.Form)) : "") +
               (i.Args.Count > 4 ? " x" + i.Args[4] : "") + (toPlayer ? " from " + self.Name : "");
    }

    // -Items: everything a script of a quest a session shares gives our player or takes from them, by where it runs: a stage's
    // fragment (in every game, but where a row keeps the stage out), and the scripts of objects, aliases, scenes and packages
    // (in the game where it happens only).
    public static string Items(string a_data)
    {
        Handings(a_data);  // the scripts' properties, wherever they are held (heldForms)
        var names = new Dictionary<uint, string>();
        for (int file = 0; file < SkyrimFiles.MASTERS.Length; file++)
        {
            var path = Path.Combine(a_data, SkyrimFiles.MASTERS[file]);
            if (File.Exists(path)) foreach (var t in ITEM_TYPES.Concat(new[] { "PERK", "SPEL", "SHOU" })) SkyrimFiles.Edids(path, file, t, names);
        }
        Func<uint, string> name = id => { string n; return names.TryGetValue(id, out n) ? n : "?"; };
        var rows = Rows(a_data).ToDictionary(r => r.Quest.Edid + " " + r.Stage, StringComparer.OrdinalIgnoreCase);
        var sb = new StringBuilder();
        foreach (var q in Game.quests.Values.Where(Game.Typed).OrderBy(x => x.Edid, StringComparer.OrdinalIgnoreCase))
            foreach (var st in q.Fragments.Keys.OrderBy(x => x))
            {
                var found = new List<string>();
                var look = new Walk { Direct = (c, f, o) => null, OwnOnly = true };
                look.Call = (f, i, o, t) => { var s = ItemCall(f, i, o, name); if (s.Length > 0 && !found.Contains(s)) found.Add(s); };
                look.Stage(q, st);
                Row row;
                foreach (var s in found) sb.Append(string.Format("{0} {1} {2} type={3}: {4}\n", rows.TryGetValue(q.Edid + " " + st, out row) ? (row.Own ? "OWN  " : "ROW  ") : "stage", q.Edid, st, q.Type, s));
            }
        foreach (var f in Game.allFuncs.Where(x => !System.Text.RegularExpressions.Regex.IsMatch(x.Obj, "^((DLC1|DLC2|BYOH)_)?(QF|TIF)_", System.Text.RegularExpressions.RegexOptions.IgnoreCase)).OrderBy(x => x.Obj, StringComparer.OrdinalIgnoreCase))
            foreach (var i in f.Code)
            {
                SkyrimFiles.Quest q;
                Game.questOfScript.TryGetValue(f.Obj, out q);
                var s = ItemCall(f, i, q, name);
                if (s.Length > 0) sb.Append(string.Format("script {0}.{1}{2}: {3}\n", f.Obj, f.State.Length > 0 ? f.State + "." : "", f.Name, s));
            }
        return sb.ToString();
    }

    // The quest a script's fragments are of: a talk's by its topic, a scene's by its record (PNAM), else by the script.
    static Dictionary<string, SkyrimFiles.Quest> FragmentQuests(string a_data)
    {
        var of = new Dictionary<string, SkyrimFiles.Quest>(StringComparer.OrdinalIgnoreCase);
        var topics = new Dictionary<uint, SkyrimFiles.Topic>(); var infos = new Dictionary<uint, SkyrimFiles.Info>();
        for (int file = 0; file < SkyrimFiles.MASTERS.Length; file++)
        {
            var path = Path.Combine(a_data, SkyrimFiles.MASTERS[file]);
            if (!File.Exists(path)) continue;
            SkyrimFiles.Dialogue(path, file, topics, infos);
            SkyrimFiles.Group(path, file, "SCEN", (type, id, body, at, size, global) =>
            {
                uint quest = 0;
                for (int s = at; s + 6 <= at + size;)
                {
                    var st = Encoding.ASCII.GetString(body, s, 4); int ss = BitConverter.ToUInt16(body, s + 4);
                    if (st == "XXXX") { s += 10 + (int)BitConverter.ToUInt32(body, s + 6) + 6; continue; }
                    if (st == "PNAM" && ss == 4) quest = global(BitConverter.ToUInt32(body, s + 6));
                    s += 6 + ss;
                }
                SkyrimFiles.Quest q;
                if (Game.quests.TryGetValue(quest, out q)) foreach (var h in SkyrimFiles.HeldBy(type, body, at, size, global)) of[h.Script] = q;
            });
        }
        foreach (var i in infos.Values)
        {
            SkyrimFiles.Topic topic; SkyrimFiles.Quest q;
            if (i.Script.Length > 0 && topics.TryGetValue(i.Topic, out topic) && Game.quests.TryGetValue(topic.Quest, out q)) of[i.Script] = q;
            if (i.Script.Length > 0) foreach (var p in i.Forms) heldForms[i.Script + "." + p.Key] = p.Value;
        }
        foreach (var q in Game.quests.Values) if (q.FragmentScript.Length > 0) of[q.FragmentScript] = q;
        return of;
    }

    // -Setters: every stage of every quest a session shares, with what sets it: a stage's fragment, a talk (TIF), a scene or a
    // package (SF, PF), or an object's, an alias's or a quest's own script with its function. "nothing found": a stage only the
    // console sets, or one set with a number known at run time.
    public static Dictionary<string, List<string>> SetBy(string a_data)
    {
        Handings(a_data);
        var of = FragmentQuests(a_data);
        var by = new Dictionary<string, List<string>>(StringComparer.OrdinalIgnoreCase);
        foreach (var f in Game.allFuncs)
        {
            SkyrimFiles.Quest mine;
            if (!of.TryGetValue(f.Obj, out mine)) Game.questOfScript.TryGetValue(f.Obj, out mine);
            HashSet<string> own = null;
            for (int n = 0; n < f.Code.Count; n++)
            {
                var i = f.Code[n];
                if (i.Op != SkyrimFiles.CALLMETHOD || !(Is(i.Args[0], "SetStage") || Is(i.Args[0], "SetCurrentStageID")) || i.Args.Count < 4) continue;
                if (own == null) own = OwnVars(f);
                var target = mine != null || !Is(i.Args[1], "self") ? QuestAt(f.Code, n, i.Args[1], mine, own) : null;
                uint form;
                if (target == null)
                {
                    var from = Whence(f.Code, n, i.Args[1], f, mine, own);
                    if (from.Form == 0 || !Game.quests.TryGetValue(from.Form, out target)) target = null;
                }
                if (target == null && heldForms.TryGetValue(f.Obj + "." + Bare(i.Args[1]), out form)) Game.quests.TryGetValue(form, out target);
                var stage = i.Args[3];
                int num;
                List<string> list;
                List<SkyrimFiles.Held> holders;
                if (!int.TryParse(stage, out num) && numbered.TryGetValue(f.Obj, out holders))
                    foreach (var h in holders)
                    {
                        KeyValuePair<uint, int> of1; SkyrimFiles.Quest to = target; int at;
                        if (h.Props.TryGetValue(Bare(i.Args[1]), out of1)) Game.quests.TryGetValue(of1.Key, out to);
                        if (to == null || !h.Ints.TryGetValue(Bare(stage), out at)) continue;
                        if (!by.TryGetValue(to.Edid + " " + at, out list)) by[to.Edid + " " + at] = list = new List<string>();
                        if (!list.Contains(f.Obj + " (its number)")) list.Add(f.Obj + " (its number)");
                    }
                HashSet<uint> owned; int w = n - 1;
                while (w >= 0 && !Is(Written(f.Code[w]), i.Args[1])) w--;
                if (target == null && w >= 0 && f.Code[w].Op == SkyrimFiles.CALLMETHOD && Is(f.Code[w].Args[0], "GetOwningQuest") && int.TryParse(stage, out num) && owners.TryGetValue(f.Obj, out owned))
                    foreach (var o in owned)
                    {
                        SkyrimFiles.Quest to;
                        if (!Game.quests.TryGetValue(o, out to)) continue;
                        if (!by.TryGetValue(to.Edid + " " + num, out list)) by[to.Edid + " " + num] = list = new List<string>();
                        if (!list.Contains(f.Obj + "." + f.Name)) list.Add(f.Obj + "." + f.Name);
                    }
                if (!int.TryParse(stage, out num)) stage = "?" + Bare(stage);
                var key = (target == null ? "?" : target.Edid) + " " + stage;
                if (!by.TryGetValue(key, out list)) by[key] = list = new List<string>();
                var who = f.Obj + "." + (f.State.Length > 0 ? f.State + "." : "") + f.Name;
                if (f.Obj.Length > 0 && target != null && Is(f.Obj, target.FragmentScript)) who = "stage " + string.Join("/", target.Fragments.Where(x => x.Value.Any(y => Is(y, f.Name))).Select(x => x.Key.ToString()).ToArray());
                if (!list.Contains(who)) list.Add(who);
            }
        }
        return by;
    }

    public static string Setters(string a_data)
    {
        var by = SetBy(a_data);
        var rows = Rows(a_data).ToDictionary(r => r.Quest.Edid + " " + r.Stage, StringComparer.OrdinalIgnoreCase);
        var sb = new StringBuilder();
        foreach (var q in Game.quests.Values.Where(Game.Typed).OrderBy(x => x.Edid, StringComparer.OrdinalIgnoreCase))
        {
            foreach (var s in q.Stages.OrderBy(x => x.Index))
            {
                List<string> list; Row row;
                by.TryGetValue(q.Edid + " " + s.Index, out list);
                sb.Append(string.Format("{0} {1} type={2}{3}{4}{5}: {6}\n", q.Edid, s.Index, q.Type, rows.TryGetValue(q.Edid + " " + s.Index, out row) ? row.Own ? " OWN" : " ROW" : "", (s.Flags & 0x02) != 0 ? " start-up" : "",
                    s.Completes ? " completes" : s.Fails ? " fails" : "", list != null ? string.Join(", ", list.ToArray()) : "nothing found"));
            }
            foreach (var k in by.Where(k => k.Key.StartsWith(q.Edid + " ?", StringComparison.OrdinalIgnoreCase))) sb.Append(k.Key + ": " + string.Join(", ", k.Value.ToArray()) + "\n");
        }
        return sb.ToString();
    }

    static readonly string[] ITEM_TYPES = { "ALCH", "AMMO", "ARMO", "BOOK", "INGR", "KEYM", "MISC", "SCRL", "SLGM", "WEAP", "LVLI", "NPC_" };
    static readonly string[] CMP = { "==", "!=", ">", ">=", "<", "<=" };

    // Whether a fragment script sets a stage of any quest (a stage made in the talk makes the talk's later items the stage's)
    static bool StagesSet(string a_script)
    {
        Game.Script sc;
        return Game.scripts.TryGetValue(a_script, out sc) && sc.Funcs.Values.Any(f => f.Code.Any(i => i.Op == SkyrimFiles.CALLMETHOD && Is(i.Args[0], "SetStage")));
    }

    // Every topic info of a quest a session may share whose own fragment (TIF__: it runs only in the game of the player
    // who talks) gives our player an item from nothing: AddItem on the player (Game.GetPlayer(), or a property whose form
    // is the player, 00000014). Each is judged as src/game/RewardRules.h judges it in the talker's game: "reward" (shared
    // with every player), "stage" (a SetStage runs before the AddItem in the fragment: the stage is made in every game,
    // so the item is counted as the stage's and not shared), "key" (a key is the door's). A RemoveItem that hands an item
    // from the speaker to the player is "hands" (it comes from a container, each world's own). Each line also says the
    // topic, the info, who says it (its GetIsID condition) and what must hold for it (its conditions on quests), so a
    // rig step can set a quest up to just before the reward. Sorted by quest editor ID, then info.
    public static string Rewards(string a_data)
    {
        Game.Load(a_data);
        var audit = Audit(a_data).ToDictionary(a => a.Quest.Id);
        var topics = new Dictionary<uint, SkyrimFiles.Topic>();
        var infos = new Dictionary<uint, SkyrimFiles.Info>();
        var names = new Dictionary<uint, string>();
        var keys = new Dictionary<uint, string>();
        for (int file = 0; file < SkyrimFiles.MASTERS.Length; file++)
        {
            var path = Path.Combine(a_data, SkyrimFiles.MASTERS[file]);
            if (!File.Exists(path)) continue;
            SkyrimFiles.Dialogue(path, file, topics, infos);
            foreach (var t in ITEM_TYPES) SkyrimFiles.Edids(path, file, t, names);
            SkyrimFiles.Edids(path, file, "KEYM", keys);
        }
        Func<uint, string> name = id => { string n; SkyrimFiles.Quest q; return names.TryGetValue(id, out n) ? n : Game.quests.TryGetValue(id, out q) ? q.Edid : string.Format("{0:X8}", id); };
        // an info's conditions but who says it: the quest ones by name, any other as f<index>(<its first parameter>)
        Func<SkyrimFiles.Info, string> when = v => string.Join(" ", v.Conds.Where(c => c.Func != 72)
            .Select(c => string.Format("{0}({1}){2}{3}{4}", SkyrimFiles.FORM_FUNCS.ContainsKey(c.Func) ? SkyrimFiles.FORM_FUNCS[c.Func] : "f" + c.Func,
                SkyrimFiles.FORM_FUNCS.ContainsKey(c.Func) ? name(c.Param) : string.Format("{0:X}", c.Param), CMP[Math.Min(c.Op, 5)], c.Value, c.Or ? "|" : "")).ToArray());
        var lines = new List<KeyValuePair<string, string>>();
        var speakers = new Dictionary<string, List<uint>>();  // by a line's key: its info's GetIsID bases
        int scanned = 0;
        foreach (var info in infos.Values)
        {
            if (info.Script.Length == 0) continue;
            SkyrimFiles.Topic topic;
            SkyrimFiles.Quest q;
            Game.Script sc;
            if (!topics.TryGetValue(info.Topic, out topic) || !Game.quests.TryGetValue(topic.Quest, out q) || !Game.Typed(q)) continue;
            if (!Game.scripts.TryGetValue(info.Script, out sc)) continue;
            ++scanned;
            foreach (var f in sc.Funcs.Values.OrderBy(x => x.Name, StringComparer.OrdinalIgnoreCase))
            {
                // each variable's form, when it holds one (a property read, the player)
                var form = new Dictionary<string, uint>(StringComparer.OrdinalIgnoreCase);
                Func<string, uint> formOf = v =>
                {
                    uint x;
                    if (form.TryGetValue(v, out x)) return x;
                    if (info.Forms.TryGetValue(Bare(v), out x)) return x;
                    return 0;
                };
                bool staged = false;
                foreach (var i in f.Code)
                {
                    if (i.Op == SkyrimFiles.CALLSTATIC && i.Args.Count >= 3 && Is(i.Args[0], "game") && Is(i.Args[1], "GetPlayer")) form[i.Args[2]] = 0x14;
                    else if (i.Op == 28 && i.Args.Count >= 3 && Is(i.Args[1], "self")) { uint x; if (info.Forms.TryGetValue(i.Args[0], out x)) form[i.Args[2]] = x; }  // propget
                    else if (i.Op == 28 && i.Args.Count >= 3)
                    {
                        // a property of a quest's script (GetOwningQuest() cast to it): its form, from the quest's record
                        var type = TypeOf(f, i.Args[1]);
                        SkyrimFiles.Quest owner;
                        uint x;
                        if (type != null && Game.questOfScript.TryGetValue(type, out owner) && owner.Forms.TryGetValue(i.Args[0], out x)) form[i.Args[2]] = x;
                    }
                    else if ((i.Op == SkyrimFiles.ASSIGN || i.Op == SkyrimFiles.CAST) && i.Args.Count >= 2 && formOf(i.Args[1]) != 0) form[i.Args[0]] = formOf(i.Args[1]);
                    else if (i.Op == SkyrimFiles.CALLMETHOD && Is(i.Args[0], "SetStage")) staged = true;
                    else if (i.Op == SkyrimFiles.CALLMETHOD && i.Args.Count >= 4 && (Is(i.Args[0], "AddItem") && formOf(i.Args[1]) == 0x14 ||
                                                                                    Is(i.Args[0], "RemoveItem") && i.Args.Count >= 7 && formOf(i.Args[6]) == 0x14))
                    {
                        bool hands = Is(i.Args[0], "RemoveItem");
                        uint item = formOf(i.Args[3]);
                        string count = i.Args.Count >= 5 ? (formOf(i.Args[4]) != 0 ? name(formOf(i.Args[4])) : i.Args[4]) : "1";
                        string verdict = hands ? "hands " : staged ? "stage " : keys.ContainsKey(item) ? "key   " : "reward";
                        var conds = when(info);
                        var who = string.Join("/", info.Conds.Where(c => c.Func == 72).Select(c => name(c.Param)).ToArray());
                        // the infos that offer this topic as a choice: the talk goes through one of them first
                        var via = string.Join(" ", infos.Values.Where(v => v.Choices.Contains(topic.Id)).Select(v =>
                        {
                            SkyrimFiles.Topic t;
                            return string.Format("{0:X8} {1}[{2}]{3}", v.Topic, topics.TryGetValue(v.Topic, out t) && t.Edid.Length > 0 ? t.Edid : "-", when(v),
                                v.Script.Length > 0 ? "{" + v.Script + (StagesSet(v.Script) ? " sets a stage" : "") + "}" : "");
                        }).Distinct().Take(4).ToArray());
                        if (via.Length > 0) conds += " via: " + via;
                        string verdictOf; Audited a; verdictOf = audit.TryGetValue(q.Id, out a) ? Plain(a.Verdict) : "?";
                        speakers[q.Edid + string.Format(" {0:X8}", info.Id)] = info.Conds.Where(c => c.Func == 72).Select(c => c.Param).ToList();
                        lines.Add(new KeyValuePair<string, string>(q.Edid + string.Format(" {0:X8}", info.Id), string.Format(
                            "{0} {1} {2:X8} ({3}) topic={4:X8} {5} info={6:X8} {7}.{8} speaker={9} item={10} {11:X8} x{12} when: {13}", verdict, q.Edid, q.Id, verdictOf,
                            topic.Id, topic.Edid.Length > 0 ? topic.Edid : "-", info.Id, info.Script, f.Name, who.Length > 0 ? who : "-", item != 0 ? name(item) : i.Args[3], item, count,
                            conds.Length > 0 ? conds : "-")));
                    }
                }
            }
        }
        // where each reward's speaker is placed (the rig walks up to that reference)
        var placed = new Dictionary<uint, SkyrimFiles.Placed>();
        var bases = new HashSet<uint>(lines.Where(l => l.Value.StartsWith("reward")).SelectMany(l => speakers[l.Key]));
        for (int file = 0; file < SkyrimFiles.MASTERS.Length; file++)
        {
            var path = Path.Combine(a_data, SkyrimFiles.MASTERS[file]);
            if (File.Exists(path)) SkyrimFiles.PlacedActors(path, file, bases, placed);
        }
        var sb = new StringBuilder();
        foreach (var l in lines.OrderBy(k => k.Key, StringComparer.OrdinalIgnoreCase))
        {
            var at = l.Value.StartsWith("reward") ? string.Join(" ", placed.Values.Where(p => speakers[l.Key].Contains(p.Base)).Take(3)
                .Select(p => string.Format("{0:X8}@{1}({2:0},{3:0},{4:0})", p.Id, p.Cell, p.X, p.Y, p.Z)).ToArray()) : "";
            sb.AppendLine(at.Length > 0 ? l.Value + " at: " + at : l.Value);
        }
        sb.AppendLine(string.Format("# topic infos with a fragment, of quests a session may share={0}; items to the player={1}: reward={2} stage={3} key={4} hands={5}", scanned, lines.Count,
            lines.Count(l => l.Value.StartsWith("reward")), lines.Count(l => l.Value.StartsWith("stage")), lines.Count(l => l.Value.StartsWith("key")), lines.Count(l => l.Value.StartsWith("hands"))));
        return sb.ToString();
    }

    // ---- the audit (src/game/QuestAudit.h, docs/QUEST-AUDIT.md) ----------------------------------------------------

    // QuestRules::OWN_QUESTS (src/game/QuestRules.h): tests/QuestTests.cpp checks the two agree, through the audit.

    static readonly string[] TABS = { "none", "main", "College", "Thieves Guild", "Dark Brotherhood", "Companions", "misc", "Daedric", "side", "Civil War", "Dawnguard", "Dragonborn" };

    public class Audited { public SkyrimFiles.Quest Quest; public int Near; public int Own; public string Verdict; public string Why; }

    // Every quest of the masters, judged as QuestRules::Classify judges it and AuditOfClass sums it up, sorted by form ID.
    public static List<Audited> Audit(string a_data)
    {
        var near = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        var own = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);  // of them, each game's own
        foreach (var r in Rows(a_data))
        {
            int n;
            near.TryGetValue(r.Quest.Edid, out n);
            near[r.Quest.Edid] = n + 1;
            own.TryGetValue(r.Quest.Edid, out n);
            if (r.Own) own[r.Quest.Edid] = n + 1;
        }
        var all = new List<Audited>();
        foreach (var q in Game.quests.Values.OrderBy(x => x.Id))
        {
            var a = new Audited { Quest = q };
            near.TryGetValue(q.Edid, out a.Near);
            own.TryGetValue(q.Edid, out a.Own);
            if (OWN_QUESTS.Any(o => string.Equals(o, q.Edid, StringComparison.OrdinalIgnoreCase))) { a.Verdict = "kNotShared"; a.Why = "kOwnList"; }
            else if (q.Type >= 1 && q.Type <= 11 && q.Edid.Length == 0) { a.Verdict = "kNotShared"; a.Why = "kNoName"; }
            else if (!Game.Typed(q)) { a.Verdict = "kNotShared"; a.Why = q.Type == 6 ? "kMisc" : "kUntyped"; }
            else if (Game.Radiant(q)) { a.Verdict = "kLimited"; a.Why = "kHostRun"; }
            else if (a.Near > 0) { a.Verdict = "kLimited"; a.Why = "kNearStages"; }
            else { a.Verdict = "kShared"; a.Why = "kWhole"; }
            all.Add(a);
        }
        return all;
    }

    // src/game/QuestAudit.h (ASCII, LF).
    public static string AuditHeader(List<Audited> a_all)
    {
        var sb = new StringBuilder();
        sb.Append("#pragma once\n\n#include \"AuditRule.h\"\n\n#include <array>\n\n");
        sb.Append("// Written by tools/questscan.ps1 -Audit from the game's own files (Skyrim.esm, Update.esm, Dawnguard.esm,\n");
        sb.Append("// HearthFires.esm, Dragonborn.esm and the scripts in Skyrim - Misc.bsa); do not edit by hand, run it again. Every quest\n");
        sb.Append("// of the base game as the game loads it, sorted by form ID: its journal tab, whether an event starts it, its flags,\n");
        sb.Append("// what the player is told of it, whether its objectives name what it picked, its stages in STAGE_RULES, and whether a session shares it, with the reason (AuditRule.h). docs/QUEST-AUDIT.md is the same\n");
        sb.Append("// list for reading.\n");
        sb.Append("namespace QuestRules\n{\n");
        sb.Append("\tinline constexpr std::array<AuditRow, " + a_all.Count + "> QUEST_AUDIT{ {\n");
        foreach (var a in a_all)
            sb.Append(string.Format("\t\t{{ 0x{0:X8}, \"{1}\", {2}, {3}, 0x{4:X4}, AuditTold::{5}, {6}, {7}, AuditVerdict::{8}, AuditWhy::{9} }},\n", a.Quest.Id, a.Quest.Edid, Math.Max(0, a.Quest.Type),
                a.Quest.Event.Length > 0 ? "true" : "false", a.Quest.Flags, a.Quest.Objectives == 0 ? "kNoObjective" : Game.Told(a.Quest) ? "kTold" : "kObjective", Game.NamesTargets(a.Quest) ? "true" : "false", a.Near, a.Verdict, a.Why));
        sb.Append("\t} };\n}\n");
        return sb.ToString();
    }

    static string WhyText(Audited a_a)
    {
        switch (a_a.Why)
        {
            case "kWhole": return "every stage as it is";
            case "kNearStages": {
                var stages = new List<string>(); int by = a_a.Near - a_a.Own;
                if (by > 0) stages.Add(by + (by == 1 ? " stage" : " stages") + " made only with the friend who did it near");
                if (a_a.Own > 0) stages.Add(a_a.Own + (a_a.Own == 1 ? " stage" : " stages") + " each player's own, never made for another");
                return string.Join("; ", stages.ToArray());
            }
            case "kHostRun": return "a radiant job: shared while it runs as the host's, with the host's targets" + (a_a.Near > 0 ? "; " + a_a.Near + " near-only " + (a_a.Near == 1 ? "stage" : "stages") : "");
            case "kOwnList": return "each player plays it for themselves";
            case "kMisc": return a_a.Quest.Objectives == 0 ? "the misc tab, and no objective"
                : !Game.Once(a_a.Quest) && !Game.Again(a_a.Quest) ? "it runs from the start of the game and sets its stages again, as one that keeps track of something does"
                : "an event starts it again and again and it tells the player nothing, as a chance encounter does";
            case "kUntyped": return !Game.Told(a_a.Quest) ? "it has an objective, but no journal entry and no line for the player" : "it runs from the start of the game and sets its stages again, as one that keeps track of something does";
            case "kNoName": return "no editor ID";
        }
        return "?";
    }

    // docs/QUEST-AUDIT.md: the counts, then every quest with a journal tab or an objective, by verdict and tab (LF).
    public static string AuditDoc(List<Audited> a_all)
    {
        var sb = new StringBuilder();
        sb.Append("# Quest audit\n\n");
        sb.Append("Written by `tools/questscan.ps1 -Audit` from the game's own files; do not edit by hand, run it again. The code reads the same list (`src/game/QuestAudit.h`): each game checks its records against it at load, and the unit tests check every row against the rules, so nothing here is left unknown. How each kind is shared is in docs/DESIGN.md, \"Quests\". Not tested in a game yet.\n\n");
        sb.Append("| Verdict | Why | Quests |\n| --- | --- | --- |\n");
        foreach (var g in a_all.GroupBy(a => a.Verdict + "|" + a.Why).OrderBy(g => g.Key))
        {
            var first = g.First();
            sb.Append(string.Format("| {0} | {1} | {2} |\n", Plain(first.Verdict), Plain(first.Why), g.Count()));
        }
        sb.Append(string.Format("| | all | {0} |\n", a_all.Count));
        foreach (var section in new[] { new[] { "kShared", "Shared" }, new[] { "kLimited", "Shared, with limits" }, new[] { "kNotShared", "Not shared (quests with a journal tab or an objective; the rest, the game's machinery, is only counted above)" } })
        {
            var rows = a_all.Where(a => a.Verdict == section[0] && (a.Why != "kUntyped" || a.Quest.Objectives > 0)).OrderBy(a => a.Quest.Type).ThenBy(a => a.Quest.Edid, StringComparer.OrdinalIgnoreCase).ToList();
            sb.Append("\n## " + section[1] + "\n\n");
            if (rows.Count == 0) { sb.Append("None.\n"); continue; }
            sb.Append("| Quest | Form ID | Tab | Why |\n| --- | --- | --- | --- |\n");
            foreach (var a in rows)
                sb.Append(string.Format("| {0} | {1:X8} | {2} | {3} |\n", a.Quest.Edid, a.Quest.Id, TABS[Math.Max(0, Math.Min(11, a.Quest.Type))], WhyText(a)));
        }
        return sb.ToString();
    }

    static string Plain(string a_name) { return a_name.Length > 1 && a_name[0] == 'k' ? char.ToLowerInvariant(a_name[1]) + a_name.Substring(2) : a_name; }

    // src/game/StageRows.h: the rows, each with what was found (ASCII, LF).
    public static string Header(string a_data)
    {
        var rows = Rows(a_data);
        var sb = new StringBuilder();
        sb.Append("#pragma once\n\n#include \"StageRule.h\"\n\n#include <array>\n\n");
        sb.Append("// Written by tools/questscan.ps1 -Write from the game's own files (Skyrim.esm, Update.esm, Dawnguard.esm,\n");
        sb.Append("// HearthFires.esm, Dragonborn.esm and the scripts in Skyrim - Misc.bsa); do not edit by hand, run it again. Each row is a\n");
        sb.Append("// stage of a quest a session may share whose fragment moves the player, or takes their screen, controls or saving away,\n");
        sb.Append("// itself or through what it calls, sets or starts (tools/questscan.cs, MoveScan): made only with the friend who did it\n");
        sb.Append("// near (StageEffect: what it does, for the log). A kOwn row takes all the player carries as they walk into a trigger: each\n");
        sb.Append("// game's own, never made from the session's word.\n");
        sb.Append("// The comment after each row is the chain the scan followed to it. A row ending in true is its quest's start-up stage:\n");
        sb.Append("// any stage made while the quest is not started starts it and runs that stage too (QuestRules::StageRowHere). A row with\n");
        sb.Append("// a condition after that is a row only while it does not hold (StageClear: a quest at a stage or past it, or the player\n");
        sb.Append("// not in a cell). Sorted by editor ID (any case), then stage.\n");
        sb.Append("namespace QuestRules\n{\n");
        sb.Append("\tinline constexpr std::array<StageRule, " + rows.Count + "> STAGE_RULES{ {\n");
        foreach (var r in rows)
        {
            var why = r.Why.Replace("\r", " ").Replace("\n", " ");
            // a form is written as it is in every game only from Skyrim.esm (always first in the load order)
            if (r.Clear != null && r.Clear.Quest == null && r.Clear.Cell >> 24 != 0) throw new Exception(r.Quest.Edid + " " + r.Stage + ": a cell of an add-on, which the rows cannot name");
            var starts = r.Quest.Startup().Contains(r.Stage);
            var startup = r.Clear == null ? (starts ? ", true" : "")
                : (starts ? ", true" : ", false") + (r.Clear.Quest != null ? ", { \"" + r.Clear.Quest.Edid + "\", " + r.Clear.Stage + " }" : ", { {}, 0, 0x" + r.Clear.Cell.ToString("X8") + " }");
            sb.Append(string.Format("\t\t{{ \"{0}\", {1}, StageVerdict::{5}, StageEffect::{2}{3} }},  // {4}\n", r.Quest.Edid, r.Stage, Effect(r.Why), startup, why, r.Own ? "kOwn" : "kMoves"));
        }
        sb.Append("\t} };\n\n");
        sb.Append("\t// What a row's stage does for good beside its effect, owed by a game that drops it (StageRule.h, StageOwed); every\n");
        sb.Append("\t// candidate and why it is one or not: tools/questscan.ps1 -Owed. Sorted as the rows.\n");
        var owed = new List<string>();
        foreach (var r in rows)
        {
            var all = Debts(r.Quest, r.Stage);
            foreach (var d in all.Where(x => NotOwed(r, x, all) == null))
            {
                if (d.Form >> 24 != 0) throw new Exception(r.Quest.Edid + " " + r.Stage + ": owes a form of an add-on, which the rows cannot name");
                owed.Add(string.Format("\t\t{{ \"{0}\", {1}, OwedKind::{2}, \"{3}\", 0x{4:X8} }},\n", r.Quest.Edid, r.Stage, d.Kind == "word" ? "kWord" : "kQuest", d.Name, d.Form));
            }
            string no;
            foreach (var g in OwedGifts(a_data, r, out no).Where(x => no == null))
            {
                if (g.Form >> 24 != 0 || g.Instead >> 24 != 0) throw new Exception(r.Quest.Edid + " " + r.Stage + ": owes an item of an add-on, which the rows cannot name");
                owed.Add(string.Format("\t\t{{ \"{0}\", {1}, OwedKind::kItem, \"{2}\", 0x{3:X8}, {4}{5} }},\n", r.Quest.Edid, r.Stage, g.Name, g.Form, g.Count, g.Instead != 0 ? ", 0x" + g.Instead.ToString("X8") : ""));
            }
        }
        sb.Append("\tinline constexpr std::array<StageOwed, " + owed.Count + "> STAGE_OWED{ {\n");
        foreach (var o in owed) sb.Append(o);
        sb.Append("\t} };\n}\n");
        return sb.ToString();
    }

    // ---- stages that lock ways out ----------------------------------------------------------------------------------

    class Way
    {
        public uint Id, Cell, Base, To;  // To: the load door it leads to, 0 for a door or a thing within its cell
        public int Lock = -1;            // the record's lock level, 255 and more: only a key
        public string Name = "";
    }

    static void Sub(byte[] b, int at, int size, string a_type, Action<int, int> a_each)
    {
        int big = -1;
        for (int s = at; s + 6 <= at + size;)
        {
            var st = Encoding.ASCII.GetString(b, s, 4);
            int ss = BitConverter.ToUInt16(b, s + 4);
            if (big >= 0) { ss = big; big = -1; }
            if (st == "XXXX") { big = (int)BitConverter.ToUInt32(b, s + 6); s += 10; continue; }
            if (st == a_type) a_each(s + 6, ss);
            s += 6 + ss;
        }
        }

    // The reference a call is made on: a property of the quest or of the script's holder, or an alias's own reference.
    static uint OnWhat(SkyrimFiles.Func f, int a_at, string a_var, Func<string, uint> a_prop, Func<string, uint> a_alias, int a_depth)
    {
        if (a_depth > 6) return 0;
        uint form = a_alias(Bare(a_var));
        if (form != 0) return form;
        form = a_prop(Bare(a_var));
        if (form != 0) return form;
        for (int k = a_at - 1; k >= 0; k--)
        {
            var i = f.Code[k];
            var op = SkyrimFiles.Text(i).Split(' ')[0];
            if ((op == "cast" || op == "assign") && i.Args.Count >= 2 && Is(i.Args[0], a_var)) return OnWhat(f, k, i.Args[1], a_prop, a_alias, a_depth + 1);
            if (op == "propget" && i.Args.Count >= 3 && Is(i.Args[2], a_var)) return a_prop(Bare(i.Args[0]));
            if (op == "callmethod" && i.Args.Count >= 3 && Is(i.Args[2], a_var) && i.Args[0].StartsWith("Get", StringComparison.OrdinalIgnoreCase)) return OnWhat(f, k, i.Args[1], a_prop, a_alias, a_depth + 1);
        }
        return 0;
    }

    // Every script function that locks a door for a key or blocks its use, with the doors out of that door's cell and what is
    // left open of them: a stage's fragment runs in every game of a session, also in that of a player still behind the door.
    // Every script function that is no stage's fragment and takes the player's controls: which it takes, whether that script gives
    // them back itself, and where it stands (a stage's own are in Rows).
    public static string Controls(string a_data)
    {
        Game.Load(a_data);
        var names = new[] { "movement", "fighting", "view", "looking", "sneaking", "menus", "activating", "journal" };
        var sb = new StringBuilder();
        foreach (var kv in Game.scripts.OrderBy(x => x.Key, StringComparer.OrdinalIgnoreCase))
        {
            SkyrimFiles.Quest quest;
            Game.questOfScript.TryGetValue(kv.Key, out quest);
            Func<SkyrimFiles.Func, string, bool> calls = (f, name) => f.Code.Any(i => i.Args.Count >= 3 && SkyrimFiles.Text(i).StartsWith("callstatic") && Is(i.Args[1], name));
            bool gives = kv.Value.Funcs.Values.Any(f => calls(f, "EnablePlayerControls"));
            foreach (var f in kv.Value.Funcs.Values)
            {
                if (StageOf(quest, f.Name) >= 0) continue;
                foreach (var i in f.Code.Where(x => x.Args.Count >= 3 && SkyrimFiles.Text(x).StartsWith("callstatic") && Is(x.Args[1], "DisablePlayerControls")))
                {
                    var took = Enumerable.Range(0, 8).Where(k => Takes(i, 3, k, k == 0 || k == 1 || k == 5 || k == 6)).Select(k => names[k]).ToArray();
                    if (took.Length == 0) continue;
                    sb.AppendLine(string.Format("{0}\t{1}.{2}{3}\t{4}\t{5}", gives ? "gives back itself" : "NOT BY ITSELF", kv.Key, f.State.Length > 0 ? f.State + "." : "", f.Name, string.Join(" ", took), quest == null ? "" : quest.Edid));
                }
            }
        }
        return sb.ToString();
    }

    public static string Locks(string a_data)
    {
        Game.Load(a_data);
        var ways = new Dictionary<uint, Way>();
        var inside = new Dictionary<uint, string>();
        var doors = new HashSet<uint>();
        var held = new List<KeyValuePair<string, SkyrimFiles.Held>>();
        for (int file = 0; file < SkyrimFiles.MASTERS.Length; file++)
        {
            var path = Path.Combine(a_data, SkyrimFiles.MASTERS[file]);
            if (!File.Exists(path)) continue;
            SkyrimFiles.Records(path, file, "DOOR", (id, b, at, size, g) => doors.Add(id));
            foreach (var type in new[] { "SCEN", "ACTI", "DOOR", "NPC_", "CONT" })
                SkyrimFiles.Records(path, file, type, (id, b, at, size, g) => { foreach (var h in SkyrimFiles.HeldBy(type, b, at, size, g)) held.Add(new KeyValuePair<string, SkyrimFiles.Held>(type + " " + id.ToString("X8"), h)); });
            uint cell = 0;
            foreach (var group in new[] { "CELL", "WRLD" })
                SkyrimFiles.Group(path, file, group, (type, id, b, at, size, g) =>
                {
                    if (type == "CELL")
                    {
                        cell = id;
                        bool interior = false; var name = "";
                        Sub(b, at, size, "DATA", (d, n) => interior = (b[d] & 1) != 0);
                        Sub(b, at, size, "EDID", (d, n) => name = Encoding.ASCII.GetString(b, d, n - 1));
                        if (interior) inside[id] = name;
                        return;
                    }
                    if (type != "REFR") return;
                    var w = new Way { Id = id, Cell = cell };
                    Sub(b, at, size, "NAME", (d, n) => w.Base = g(BitConverter.ToUInt32(b, d)));
                    Sub(b, at, size, "XTEL", (d, n) => w.To = g(BitConverter.ToUInt32(b, d)));
                    Sub(b, at, size, "XLOC", (d, n) => w.Lock = b[d]);
                    Sub(b, at, size, "EDID", (d, n) => w.Name = Encoding.ASCII.GetString(b, d, n - 1));
                    ways[id] = w;
                    foreach (var h in SkyrimFiles.HeldBy(type, b, at, size, g)) held.Add(new KeyValuePair<string, SkyrimFiles.Held>("REFR " + id.ToString("X8"), h));
                });
        }
        var sb = new StringBuilder();
        var exits = ways.Values.Where(w => w.To != 0).ToLookup(w => w.Cell);
        Func<uint, string> where = c => { string n; return inside.TryGetValue(c, out n) ? n + " " + c.ToString("X8") : "outside"; };
        Action<string, SkyrimFiles.Func, Func<string, uint>, Func<string, uint>> look = (who, f, prop, alias) =>
        {
            var shut = new Dictionary<uint, string>();
            for (int k = 0; k < f.Code.Count; k++)
            {
                var i = f.Code[k];
                if (i.Args.Count < 3 || SkyrimFiles.Text(i).Split(' ')[0] != "callmethod") continue;
                int level = 0;
                bool locks = Is(i.Args[0], "Lock") && (i.Args.Count < 4 || Is(i.Args[3], "True"));
                bool key = Is(i.Args[0], "SetLockLevel") && i.Args.Count >= 4 && int.TryParse(i.Args[3], out level) && level >= 255;
                bool blocks = Is(i.Args[0], "BlockActivation") && (i.Args.Count < 4 || Is(i.Args[3], "True"));
                if (!locks && !key && !blocks) continue;
                var on = Is(i.Args[1], "self") ? alias("self") : OnWhat(f, k, i.Args[1], prop, alias, 0);
                Way w;
                if (on == 0 || !ways.TryGetValue(on, out w)) { sb.AppendLine("?\t" + who + "\t" + i.Args[0] + " on " + i.Args[1] + (on != 0 ? " " + on.ToString("X8") : "")); continue; }
                if (!doors.Contains(w.Base)) continue;
                string had; shut.TryGetValue(on, out had);
                shut[on] = had + (locks ? "lock " : key ? "key " : "block ");
            }
            foreach (var kv in shut.ToList()) { var w = ways[kv.Key]; if (w.To != 0 && !kv.Value.StartsWith("block") && !shut.ContainsKey(w.To)) shut[w.To] = kv.Value + "(its other side) "; }
            foreach (var g in shut.Keys.Where(d => ways.ContainsKey(d)).GroupBy(d => ways[d].Cell))
            {
                var all = exits[g.Key].ToList();
                bool interior = inside.ContainsKey(g.Key);
                Func<Way, bool> closed = w => { Way o; return shut.ContainsKey(w.Id) || w.Lock >= 255 || ways.TryGetValue(w.To, out o) && o.Lock >= 255; };
                var left = all.Where(w => !closed(w)).ToList();
                var verdict = !interior ? "outside" : g.Any(d => ways[d].To != 0) ? (left.Count == 0 ? "ALL" : "some") : "within";
                sb.AppendLine(string.Format("{0}\t{1}\t{2}\t{3}\tdoors out {4}, left {5}: {6}", verdict, who, where(g.Key),
                    string.Join("; ", g.Select(d => d.ToString("X8") + " " + ways[d].Name + " " + shut[d].Trim() + (ways[d].Lock >= 0 ? " record " + ways[d].Lock : ""))),
                    all.Count, left.Count, string.Join(" ", left.Take(4).Select(w => w.Id.ToString("X8")))));
            }
        };
        foreach (var q in Game.quests.Values.OrderBy(x => x.Edid, StringComparer.OrdinalIgnoreCase))
        {
            Game.Script script;
            if (!Game.scripts.TryGetValue(q.FragmentScript, out script)) continue;
            Func<string, uint> prop = n => { uint v; return q.Forms.TryGetValue(n, out v) && v != q.Id ? v : 0; };
            Func<string, uint> alias = n => { uint v; return n.StartsWith("Alias_", StringComparison.OrdinalIgnoreCase) && q.AliasRefs.TryGetValue(n.Substring(6), out v) ? v : 0; };
            foreach (var kv in q.Fragments.OrderBy(k => k.Key))
                foreach (var name in kv.Value) { SkyrimFiles.Func f; if (script.Funcs.TryGetValue(name, out f)) look("stage " + q.Edid + " " + kv.Key + (q.Type < 0 ? "" : " type=" + q.Type), f, prop, alias); }
            foreach (var other in q.Scripts.Where(s => !Is(s, q.FragmentScript)))
                if (Game.scripts.TryGetValue(other, out script))
                    foreach (var f in script.Funcs.Values) look("quest script " + q.Edid + " " + other + "." + f.Name, f, prop, alias);
        }
        foreach (var kv in held)
        {
            Game.Script script;
            if (!Game.scripts.TryGetValue(kv.Value.Script, out script)) continue;
            var h = kv.Value;
            uint self = kv.Key.StartsWith("REFR ") ? Convert.ToUInt32(kv.Key.Substring(5), 16) : 0;
            Func<string, uint> prop = n => { KeyValuePair<uint, int> v; return h.Props.TryGetValue(n, out v) && v.Value < 0 ? v.Key : 0; };
            Func<string, uint> alias = n => Is(n, "self") ? self : 0;
            foreach (var f in script.Funcs.Values) look(kv.Key + " " + h.Script + "." + f.Name, f, prop, alias);
        }
        return sb.ToString();
    }
}
