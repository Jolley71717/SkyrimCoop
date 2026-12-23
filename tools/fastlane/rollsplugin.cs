// The two plugins of the shared enemy rolls' lane (tools/fastlane/rolls.ps1), written from the game's own files at test
// time: nothing of the game is in the repository, and the files go again after the run. Compiled by rolls.ps1 (Windows
// PowerShell 5.1) together with tools/questscan.cs, whose reader of master files it uses.
//
// SCRolls.esp (master Skyrim.esm): a cell of its own (SCRollsCell) with a floor, in an encounter zone that never resets,
// and in it levelled NPCs of a list the plugin adds (SCRollsList, ten picks, each with as much gold as its number says,
// so what was picked can be read in any version of the mod by `loot inv`), of a list of the base game, and one that a quest
// that runs from the start holds in an alias.
// SCRollsChange.esp (masters Skyrim.esm, SCRolls.esp): the base game's list changed: it gives the plugin's pick 10 alone.
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

public static class RollsPlugin
{
    const uint OWN = 0x01000000;  // the plugin's own forms: after its one master
    public const int PICKS = 10;
    public const int EACH = 8;    // of each kind of levelled NPC
    public static readonly int[] LEVELS = { 1, 2, 4, 6, 8, 12, 16, 20, 24, 30 };

    // Numbers within SCRolls.esp.
    public const uint ZONE = 0x800, PICK = 0x801, LIST = 0x810, WITH_RESPAWN = 0x820, NO_RESPAWN = 0x821, CELL = 0x900, QUEST = 0x950;
    public const uint FLOORS = 0x960, REFS_RESPAWN = 0xA00, REFS_NO_RESPAWN = 0xA10, REFS_BASE_GAME = 0xA20, REF_QUEST = 0xA30;

    // The base game's: a plain man to make picks of, a bare cell, a floor of 2048 by 512 whose top is at 0, gold, the
    // marker a coc puts the player at, a levelled bandit and the list it is rolled from.
    const uint MAN = 0x000558F1, BARE_CELL = 0x000196B7, FLOOR = 0x0009FA43, GOLD = 0x0000000F, COC_MARKER = 0x00000032, BANDIT = 0x0003DECB, BANDIT_LIST = 0x00039CFC;

    class Out
    {
        public readonly MemoryStream Bytes = new MemoryStream();
        readonly BinaryWriter w;
        public Out() { w = new BinaryWriter(Bytes); }
        public Out Sub(string a_type, byte[] a_data) { w.Write(Encoding.ASCII.GetBytes(a_type)); w.Write((ushort)a_data.Length); w.Write(a_data); return this; }
        public Out Text(string a_type, string a_text) { return Sub(a_type, Encoding.ASCII.GetBytes(a_text + "\0")); }
        public Out U32(string a_type, uint a_value) { return Sub(a_type, BitConverter.GetBytes(a_value)); }
    }

    static int records;

    static byte[] Record(string a_type, uint a_flags, uint a_id, Out a_body)
    {
        ++records;
        var bytes = new MemoryStream();
        var w = new BinaryWriter(bytes);
        w.Write(Encoding.ASCII.GetBytes(a_type));
        w.Write((uint)a_body.Bytes.Length);
        w.Write(a_flags);
        w.Write(a_id);
        w.Write(0u);          // version control
        w.Write((ushort)44);  // the form version Skyrim SE writes
        w.Write((ushort)0);
        w.Write(a_body.Bytes.ToArray());
        return bytes.ToArray();
    }

    static byte[] Group(byte[] a_label, int a_type, params byte[][] a_parts)
    {
        ++records;
        var bytes = new MemoryStream();
        var w = new BinaryWriter(bytes);
        int size = 24;
        foreach (var part in a_parts) size += part.Length;
        w.Write(Encoding.ASCII.GetBytes("GRUP"));
        w.Write(size);
        w.Write(a_label);
        w.Write(a_type);
        w.Write(0u);
        w.Write(0u);
        foreach (var part in a_parts) w.Write(part);
        return bytes.ToArray();
    }

    static byte[] Top(string a_type, params byte[][] a_parts) { return Group(Encoding.ASCII.GetBytes(a_type), 0, a_parts); }

    static void Save(string a_path, string[] a_masters, params byte[][] a_groups)
    {
        int count = records;
        var head = new Out();
        var hedr = new byte[12];
        BitConverter.GetBytes(1.7f).CopyTo(hedr, 0);
        BitConverter.GetBytes(count).CopyTo(hedr, 4);
        BitConverter.GetBytes(0xB00u).CopyTo(hedr, 8);
        head.Sub("HEDR", hedr).Text("CNAM", "SkyrimCoop fast lane");
        foreach (var master in a_masters) head.Text("MAST", master).Sub("DATA", new byte[8]);
        using (var file = File.Create(a_path))
        {
            var tes4 = Record("TES4", 0, 0, head);
            file.Write(tes4, 0, tes4.Length);
            foreach (var group in a_groups) file.Write(group, 0, group.Length);
        }
        records = 0;
    }

    struct Sub { public string Type; public byte[] Data; }

    static List<Sub> Read(string a_master, string a_type, uint a_id)
    {
        var out_ = new List<Sub>();
        SkyrimFiles.Records(a_master, 0, a_type, (id, body, at, size, global) =>
        {
            if (id != a_id) return;
            for (int s = at; s < at + size; s += 6 + BitConverter.ToUInt16(body, s + 4))
            {
                var data = new byte[BitConverter.ToUInt16(body, s + 4)];
                Array.Copy(body, s + 6, data, 0, data.Length);
                out_.Add(new Sub { Type = Encoding.ASCII.GetString(body, s, 4), Data = data });
            }
        });
        if (out_.Count == 0) throw new Exception(string.Format("{0} {1:X8} is not in {2}", a_type, a_id, a_master));
        return out_;
    }

    // An NPC made of the plain man: of no faction, that starts no fight. a_list != 0: a levelled one, everything but its
    // flags taken from what the list gives (the template flags of the base game's own levelled bandits, less "base data").
    static byte[] Npc(List<Sub> a_man, uint a_number, string a_name, uint a_flags, int a_level, int a_gold, uint a_list)
    {
        var o = new Out();
        foreach (var sub in a_man)
        {
            switch (sub.Type)
            {
            case "EDID": o.Text("EDID", a_name); break;
            case "ACBS":
                var acbs = (byte[])sub.Data.Clone();
                BitConverter.GetBytes(a_flags).CopyTo(acbs, 0);
                BitConverter.GetBytes((ushort)a_level).CopyTo(acbs, 8);
                BitConverter.GetBytes((ushort)(a_list != 0 ? 0x0F7F : 0)).CopyTo(acbs, 18);
                o.Sub("ACBS", acbs);
                break;
            case "RNAM":
                if (a_list != 0) o.U32("TPLT", a_list);  // stands before the race
                o.Sub(sub.Type, sub.Data);
                break;
            case "AIDT":
                var gold = new byte[8];
                BitConverter.GetBytes(GOLD).CopyTo(gold, 0);
                BitConverter.GetBytes(a_gold).CopyTo(gold, 4);
                if (a_gold > 0) o.U32("COCT", 1).Sub("CNTO", gold);
                var ai = (byte[])sub.Data.Clone();
                ai[0] = 0;  // unaggressive
                o.Sub("AIDT", ai);
                break;
            case "FULL": o.Text("FULL", a_name); break;
            case "SNAM": case "PKID": case "CRIF": case "VTCK": break;
            default: o.Sub(sub.Type, sub.Data); break;
            }
        }
        return Record("NPC_", 0, OWN | a_number, o);
    }

    static byte[] Entry(int a_level, uint a_form)
    {
        var b = new byte[12];
        BitConverter.GetBytes((uint)a_level).CopyTo(b, 0);
        BitConverter.GetBytes(a_form).CopyTo(b, 4);
        BitConverter.GetBytes(1u).CopyTo(b, 8);
        return b;
    }

    // The list's way to pick: of all entries at or below the level (flag 1), one for each.
    static Out List(string a_name, Action<Out> a_entries, int a_count)
    {
        var o = new Out().Text("EDID", a_name).Sub("OBND", new byte[12]).Sub("LVLD", new byte[] { 0 }).Sub("LVLF", new byte[] { 3 }).Sub("LLCT", new byte[] { (byte)a_count });
        a_entries(o);
        return o;
    }

    static byte[] At(string a_type, uint a_number, uint a_base, float a_x, float a_y, float a_z, bool a_persistent)
    {
        var place = new byte[24];
        BitConverter.GetBytes(a_x).CopyTo(place, 0);
        BitConverter.GetBytes(a_y).CopyTo(place, 4);
        BitConverter.GetBytes(a_z).CopyTo(place, 8);
        return Record(a_type, a_persistent ? 0x400u : 0u, OWN | a_number, new Out().U32("NAME", a_base).Sub("DATA", place));
    }

    static byte[] Label(int a_number) { return BitConverter.GetBytes(a_number); }

    public static void Write(string a_data, string a_folder)
    {
        var master = Path.Combine(a_data, "Skyrim.esm");
        var man = Read(master, "NPC_", MAN);
        records = 0;

        var zone = new byte[12];
        zone[9] = 1;    // from level 1
        zone[10] = 1;   // never resets
        var zones = Top("ECZN", Record("ECZN", 0, OWN | ZONE, new Out().Text("EDID", "SCRollsNever").Sub("DATA", zone)));

        var npcs = new List<byte[]>();
        for (int i = 0; i < PICKS; ++i) npcs.Add(Npc(man, PICK + (uint)i, "SCRollsPick" + (i + 1), 0, LEVELS[i], i + 1, 0));
        npcs.Add(Npc(man, WITH_RESPAWN, "SCRollsRespawns", 0x08, 1, 0, OWN | LIST));
        npcs.Add(Npc(man, NO_RESPAWN, "SCRollsStays", 0, 1, 0, OWN | LIST));

        var list = Top("LVLN", Record("LVLN", 0, OWN | LIST, List("SCRollsList", o =>
        {
            for (int i = 0; i < PICKS; ++i) o.Sub("LVLO", Entry(LEVELS[i], OWN | (PICK + (uint)i)));
        }, PICKS)));

        // A quest that runs from the start and holds one of them in an alias (a forced reference), as the game's own do.
        var quest = Top("QUST", Record("QUST", 0, OWN | QUEST, new Out().Text("EDID", "SCRollsQuest")
            .Sub("DNAM", new byte[] { 0x11, 0, 0x1E, 0, 0, 0, 0, 0, 0, 0, 0, 0 }).Sub("NEXT", new byte[0]).U32("ANAM", 1).U32("ALST", 0).Text("ALID", "Held")
            .U32("FNAM", 0).U32("ALFR", OWN | REF_QUEST).U32("VTCK", 0).Sub("ALED", new byte[0])));

        var cell = new Out();
        foreach (var sub in Read(master, "CELL", BARE_CELL))
        {
            if (sub.Type == "EDID") cell.Text("EDID", "SCRollsCell");
            else if (sub.Type == "FULL") cell.Text("FULL", "Shared rolls");
            else if (sub.Type == "DATA") cell.Sub("DATA", new byte[] { 1, 0 });  // inside
            else cell.Sub(sub.Type, sub.Data);
        }
        cell.U32("XEZN", OWN | ZONE);
        // Persistent: the one the quest holds. The rest, as most of the game's, come and go with the cell.
        var held = Group(Label((int)(OWN | CELL)), 8, At("ACHR", REF_QUEST, OWN | NO_RESPAWN, 700, 700, 8, true));
        var rest = new List<byte[]>();
        for (uint i = 0; i < 4; ++i) rest.Add(At("REFR", FLOORS + i, FLOOR, 0, -768 + 512 * i, 0, false));
        rest.Add(At("REFR", FLOORS + 8, COC_MARKER, 0, -850, 8, false));
        for (uint i = 0; i < EACH; ++i)
        {
            rest.Add(At("ACHR", REFS_RESPAWN + i, OWN | WITH_RESPAWN, -700 + 200 * i, -200, 8, false));
            rest.Add(At("ACHR", REFS_NO_RESPAWN + i, OWN | NO_RESPAWN, -700 + 200 * i, 150, 8, false));
            rest.Add(At("ACHR", REFS_BASE_GAME + i, BANDIT, -700 + 200 * i, 500, 8, false));
        }
        var inside = Group(Label((int)(OWN | CELL)), 6, held, Group(Label((int)(OWN | CELL)), 9, rest.ToArray()));
        var cells = Top("CELL", Group(Label((int)(CELL % 10)), 2, Group(Label((int)(CELL / 10 % 10)), 3, Record("CELL", 0, OWN | CELL, cell), inside)));
        Save(Path.Combine(a_folder, "SCRolls.esp"), new[] { "Skyrim.esm" }, zones, Top("NPC_", npcs.ToArray()), list, cells, quest);

        var change = Top("LVLN", Record("LVLN", 0, BANDIT_LIST, List("LCharBanditMelee1H", o => o.Sub("LVLO", Entry(1, OWN | (PICK + PICKS - 1))), 1)));
        Save(Path.Combine(a_folder, "SCRollsChange.esp"), new[] { "Skyrim.esm", "SCRolls.esp" }, change);
    }
}
