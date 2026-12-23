// Writes SCLooks.esp with its meshes, textures and slider data (tools/looksmod/README.md): clothes and hair of ours for tests,
// from nothing but this file. It names records of Skyrim.esm by id and holds none of them, and nothing of any other mod. The
// meshes are boxes of many points around a bone, each with its own colour. Written for Windows PowerShell 5.1's compiler (C# 5).
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

public static class LooksMod
{
    const uint OURS = 0x01000000;
    // Skyrim.esm: the race every armour is for, the menu's races and their vampires, the list of races a person's hair is for
    const uint EVERY_RACE = 0x00000019, PEOPLE = 0x000A803F;
    static readonly uint[] RACES = { 0x13740, 0x13741, 0x13742, 0x13743, 0x13744, 0x13745, 0x13746, 0x13747, 0x13748, 0x13749, 0x67CD8, 0x8883A, 0x8883C, 0x8883D, 0x88840, 0x88844, 0x88845, 0x88794, 0xA82B9, 0x88846, 0x88884, 0xA82BA };

    class W
    {
        readonly MemoryStream m = new MemoryStream();
        public int Length { get { return (int)m.Length; } }
        public W U8(int v) { m.WriteByte((byte)v); return this; }
        public W U16(int v) { return Raw(BitConverter.GetBytes((ushort)v)); }
        public W U32(uint v) { return Raw(BitConverter.GetBytes(v)); }
        public W I32(int v) { return Raw(BitConverter.GetBytes(v)); }
        public W F(params float[] v) { foreach (var x in v) Raw(BitConverter.GetBytes(x)); return this; }
        public W Raw(byte[] v) { m.Write(v, 0, v.Length); return this; }
        public W Text(string v) { return Raw(Encoding.ASCII.GetBytes(v)); }
        public W Sized(string v) { return U32((uint)v.Length).Text(v); }
        public W Short(string v) { return U8(v.Length + 1).Text(v).U8(0); }
        public W Sub(string tag, W v) { var b = v.Bytes(); return Text(tag).U16(b.Length).Raw(b); }
        public W Z(string tag, string v) { return Sub(tag, new W().Text(v).U8(0)); }
        public byte[] Bytes() { return m.ToArray(); }
    }

    // ---------------- a mesh ----------------

    class Mesh
    {
        public readonly List<float[]> Points = new List<float[]>(), Normals = new List<float[]>(), Tangents = new List<float[]>(), Places = new List<float[]>();
        public readonly List<int> Triangles = new List<int>();

        // A box around a place, each side of n by n squares: 6 (n+1)^2 points.
        public static Mesh Box(float x, float y, float z, float sx, float sy, float sz, int n)
        {
            var mesh = new Mesh();
            var size = new[] { sx, sy, sz };
            var at = new[] { x, y, z };
            for (int side = 0; side < 6; side++)
            {
                int up = side / 2, u = (up + 1) % 3, v = (up + 2) % 3, first = mesh.Points.Count;
                float way = side % 2 == 0 ? 1 : -1;
                for (int i = 0; i <= n; i++) for (int j = 0; j <= n; j++)
                {
                    var p = new float[3]; var normal = new float[3]; var tangent = new float[3];
                    p[up] = at[up] + way * size[up]; p[u] = at[u] + (2f * i / n - 1) * size[u]; p[v] = at[v] + (2f * j / n - 1) * size[v];
                    normal[up] = way; tangent[u] = 1;
                    mesh.Points.Add(p); mesh.Normals.Add(normal); mesh.Tangents.Add(tangent); mesh.Places.Add(new[] { (float)i / n, (float)j / n });
                    if (i == n || j == n) continue;
                    int a = first + i * (n + 1) + j, b = a + n + 1;
                    mesh.Triangles.AddRange(way > 0 ? new[] { a, b, b + 1, a, b + 1, a + 1 } : new[] { a, b + 1, b, a, a + 1, b + 1 });
                }
            }
            return mesh;
        }
    }

    static ushort Half(float v)  // for 0 to 1
    {
        if (v <= 0) return 0;
        int e = 15; while (v < 1 && e > 1) { v *= 2; e--; }
        return (ushort)((e << 10) | (int)((v - 1) * 1024));
    }
    static int Unit(float v) { return (int)Math.Round((v + 1) * 127.5f); }

    // A file the game reads as it does its own armour's and hair's: one shape on one bone, its points as that bone has them.
    static byte[] Nif(string name, Mesh mesh, string bone, int part, string texture, bool hair, bool clear, float heel, string sliders)
    {
        var strings = new List<string>(); var types = new List<string>(); var blocks = new List<byte[]>(); var kinds = new List<int>();
        Func<string, int> text = s => { int k = strings.IndexOf(s); if (k < 0) { k = strings.Count; strings.Add(s); } return k; };
        Action<string, W> block = (type, w) => { int k = types.IndexOf(type); if (k < 0) { k = types.Count; types.Add(type); } kinds.Add(k); blocks.Add(w.Bytes()); };
        Func<int, int[], W> thing = (n, extras) => { var w = new W().I32(n).U32((uint)extras.Length); foreach (var e in extras) w.I32(e); return w.I32(-1); };
        Func<W, W> placed = w => w.U32(14).F(0, 0, 0).F(1, 0, 0, 0, 1, 0, 0, 0, 1).F(1).I32(-1);
        int count = mesh.Points.Count, triangles = mesh.Triangles.Count / 3;

        // 0 the file, 1 the bone, 2 the shape, 3 its skin, 4, 5, 6 how it is drawn, 7 its textures, then what it may have
        var more = new List<int>(); int next = 8;
        int alpha = clear || hair ? next++ : -1;
        int heelAt = -1, slidersAt = -1;
        if (heel != 0) more.Add(heelAt = next++);
        if (sliders != null) more.Add(slidersAt = next++);

        block("NiNode", placed(thing(text(name), new int[0])).U32(2).I32(1).I32(2).U32(0));
        block("NiNode", placed(thing(text(bone), new int[0])).U32(0).U32(0));

        // the points as the graphics card takes them: hair's own places are kept apart, since the game moves them
        uint low = hair ? 0x43210047u : 0x7065040Au, high = hair ? 0x0047A000u : 0x0005B000u;
        int stride = hair ? 28 : 40;
        var shape = placed(thing(text(name), more.ToArray())).F(0, 0, 0, 0).I32(3).I32(6).I32(alpha).U32(low).U32(high).U16(0).U16(hair ? count : 0).U32(0).U32(0);
        if (hair)
        {
            shape.U32((uint)count * 16);
            for (int i = 0; i < count; i++) shape.F(mesh.Points[i]).F(mesh.Tangents[i][0]);
        }
        block(hair ? "BSDynamicTriShape" : "BSTriShape", shape);
        block("BSDismemberSkinInstance", new W().I32(4).I32(5).I32(0).U32(1).I32(1).U32(1).U16(257).U16(part));

        float far = 0;
        foreach (var p in mesh.Points) far = Math.Max(far, (float)Math.Sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]));
        var skin = new W().F(1, 0, 0, 0, 1, 0, 0, 0, 1).F(0, 0, 0).F(1).U32(1).U8(1).F(1, 0, 0, 0, 1, 0, 0, 0, 1).F(0, 0, 0).F(1).F(0, 0, 0, far).U16(count);
        for (int i = 0; i < count; i++) skin.U16(i).F(1);
        block("NiSkinData", skin);

        var parts = new W().U32(1).U32((uint)(count * stride)).U32((uint)stride).U32(low).U32(high);
        for (int i = 0; i < count; i++)
        {
            float[] n = mesh.Normals[i], t = mesh.Tangents[i];
            var b = new[] { n[1] * t[2] - n[2] * t[1], n[2] * t[0] - n[0] * t[2], n[0] * t[1] - n[1] * t[0] };
            if (!hair) parts.F(mesh.Points[i]).F(b[0]);
            parts.U16(Half(mesh.Places[i][0])).U16(Half(mesh.Places[i][1]));
            parts.U8(Unit(n[0])).U8(Unit(n[1])).U8(Unit(n[2])).U8(Unit(b[1])).U8(Unit(t[0])).U8(Unit(t[1])).U8(Unit(t[2])).U8(Unit(b[2]));
            if (hair) parts.U32(0xFFFFFFFF);  // its colour
            parts.U16(0x3C00).U16(0).U16(0).U16(0).U32(0);
        }
        parts.U16(count).U16(triangles).U16(1).U16(0).U16(4).U16(0).U8(1);
        for (int i = 0; i < count; i++) parts.U16(i);
        parts.U8(1);
        for (int i = 0; i < count; i++) parts.F(1, 0, 0, 0);
        parts.U8(1);
        foreach (var v in mesh.Triangles) parts.U16(v);
        parts.U8(1);
        for (int i = 0; i < count; i++) parts.U32(0);
        parts.U8(0).U8(0).U32(low).U32(high);
        foreach (var v in mesh.Triangles) parts.U16(v);
        block("NiSkinPartition", parts);

        var look = new W().U32(hair ? 6u : 0u).I32(-1).U32(0).I32(-1).U32(hair ? 0x8244030Bu : 0x82400303u).U32(hair ? 0x00208021u : 0x00008001u).F(0, 0, 1, 1).I32(7).F(0, 0, 0, 1).U32(3).F(1, 0, 80, 1, 1, 1, 1, 0.3f, 2);
        if (hair) look.F(0.16f, 0.16f, 0.16f);
        block("BSLightingShaderProperty", look);
        var set = new W().U32(9).Sized(texture).Sized("textures\\sclooks\\flat_n.dds");
        for (int i = 2; i < 9; i++) set.Sized("");
        block("BSShaderTextureSet", set);
        if (alpha >= 0) block("NiAlphaProperty", thing(-1, new int[0]).U16(0x12ED).U8(clear ? 0 : 128));
        if (heelAt >= 0) block("NiFloatExtraData", new W().I32(text("HH_OFFSET")).F(heel));
        if (slidersAt >= 0) block("NiStringExtraData", new W().I32(text("BODYTRI")).I32(text(sliders)));

        var file = new W().Text("Gamebryo File Format, Version 20.2.0.7\n").U32(0x14020007).U8(1).U32(12).U32((uint)blocks.Count).U32(100).Short("SkyrimCoop").Short("").Short("a test piece").U16(types.Count);
        foreach (var t in types) file.Sized(t);
        foreach (var k in kinds) file.U16(k);
        foreach (var b in blocks) file.U32((uint)b.Length);
        int longest = 0;
        foreach (var s in strings) longest = Math.Max(longest, s.Length);
        file.U32((uint)strings.Count).U32((uint)longest);
        foreach (var s in strings) file.Sized(s);
        file.U32(0);
        foreach (var b in blocks) file.Raw(b);
        return file.U32(1).U32(0).Bytes();
    }

    // One slider's data for one shape: every point moved outwards from the bone.
    static byte[] Tri(string shape, string slider, Mesh mesh)
    {
        const float STEP = 0.001f;
        var w = new W().Text("PIRT").U16(1).U8(shape.Length).Text(shape).U16(1).U8(slider.Length).Text(slider).F(STEP).U16(mesh.Points.Count);
        for (int i = 0; i < mesh.Points.Count; i++)
        {
            w.U16(i);
            for (int a = 0; a < 3; a++) w.U16((short)Math.Round(mesh.Normals[i][a] * 4 / STEP));
        }
        return w.U16(0).Bytes();
    }

    // 8 by 8 of one colour, 32 bits a point, as every graphics card reads it.
    static byte[] Dds(uint argb)
    {
        var w = new W().Text("DDS ").U32(124).U32(0x100F).U32(8).U32(8).U32(32).U32(0).U32(0);
        for (int i = 0; i < 11; i++) w.U32(0);
        w.U32(32).U32(0x41).U32(0).U32(32).U32(0x00FF0000).U32(0x0000FF00).U32(0x000000FF).U32(0xFF000000).U32(0x1000).U32(0).U32(0).U32(0).U32(0);
        for (int i = 0; i < 64; i++) w.U32(argb);
        return w.Bytes();
    }

    // ---------------- records ----------------

    static int records;
    static byte[] Record(string type, uint flags, uint id, W body)
    {
        ++records;
        var b = body.Bytes();
        return new W().Text(type).U32((uint)b.Length).U32(flags).U32(id).U32(0).U16(44).U16(0).Raw(b).Bytes();
    }
    static byte[] Group(string type, W inside)
    {
        ++records;
        return new W().Text("GRUP").U32((uint)inside.Length + 24).Text(type).U32(0).U32(0).U32(0).Raw(inside.Bytes()).Bytes();
    }

    // A piece of clothing: the slot it is on, the bone it sits at, how large, what colour.
    class Piece { public int Slot; public string Bone; public float Size; public uint Colour; public int N = 6; public bool Clear, Sliders; public float Heel; }

    const string SPINE = "NPC Spine2 [Spn2]", PELVIS = "NPC Pelvis [Pelv]";
    static readonly Piece[] PIECES =
    {
        new Piece { Slot = 32, Bone = "NPC Spine1 [Spn1]", Size = 11, Colour = 0xFF803030, N = 24, Sliders = true },
        new Piece { Slot = 33, Bone = "NPC R Hand [RHnd]", Size = 5, Colour = 0xFF308030 },
        new Piece { Slot = 37, Bone = "NPC R Foot [Rft ]", Size = 6, Colour = 0xFF303080, Heel = 6 },
        new Piece { Slot = 44, Bone = "NPC Head [Head]", Size = 2, Colour = 0xFF909030 },
        new Piece { Slot = 45, Bone = "NPC Neck [Neck]", Size = 4, Colour = 0xFF309090 },
        new Piece { Slot = 46, Bone = SPINE, Size = 12, Colour = 0xFF903090 },
        new Piece { Slot = 47, Bone = SPINE, Size = 7, Colour = 0xFFB06020 },
        new Piece { Slot = 48, Bone = PELVIS, Size = 8, Colour = 0xFF20B060 },
        new Piece { Slot = 49, Bone = PELVIS, Size = 10, Colour = 0xFF6020B0 },
        new Piece { Slot = 52, Bone = PELVIS, Size = 9, Colour = 0xFFB02060 },
        new Piece { Slot = 53, Bone = "NPC R Thigh [RThg]", Size = 7, Colour = 0xFF60B020 },
        new Piece { Slot = 54, Bone = "NPC L Calf [LClf]", Size = 6, Colour = 0xFF2060B0 },
        new Piece { Slot = 55, Bone = "NPC Head [Head]", Size = 3, Colour = 0xFFD0D0D0 },
        new Piece { Slot = 56, Bone = SPINE, Size = 14, Colour = 0x60FFFFFF, Clear = true, N = 16 },  // over the others, seen through
        new Piece { Slot = 57, Bone = "NPC L Clavicle [LClv]", Size = 5, Colour = 0xFF404040 },
        new Piece { Slot = 58, Bone = "NPC L UpperArm [LUar]", Size = 5, Colour = 0xFFC08040 },
        new Piece { Slot = 59, Bone = "NPC L Forearm [LLar]", Size = 5, Colour = 0xFF40C080 },
        new Piece { Slot = 60, Bone = "NPC R Forearm [RLar]", Size = 5, Colour = 0xFF8040C0 },
    };

    // Into a_into, laid out as the game's Data folder. What it made, a line each.
    public static string[] Write(string a_into)
    {
        records = 0;
        var said = new List<string>();
        var meshes = Path.Combine(a_into, "meshes\\sclooks"); var textures = Path.Combine(a_into, "textures\\sclooks");
        Directory.CreateDirectory(meshes); Directory.CreateDirectory(textures);
        File.WriteAllBytes(Path.Combine(textures, "flat_n.dds"), Dds(0xFF8080FF));
        File.WriteAllBytes(Path.Combine(textures, "hair.dds"), Dds(0xFFB0B0B0));
        File.WriteAllBytes(Path.Combine(textures, "mark.dds"), Dds(0xFFFFFFFF));   // a picture for the skin
        File.WriteAllBytes(Path.Combine(textures, "skin.dds"), Dds(0xFFC09070));   // another skin

        var addons = new W(); var armours = new W(); var hairs = new W();
        foreach (var p in PIECES)
        {
            string name = "SCLooks" + p.Slot, file = "sclooks\\s" + p.Slot + ".nif";
            var mesh = Mesh.Box(0, 0, 0, p.Size, p.Size, p.Size, p.N);
            File.WriteAllBytes(Path.Combine(textures, "s" + p.Slot + ".dds"), Dds(p.Colour));
            File.WriteAllBytes(Path.Combine(meshes, "s" + p.Slot + ".nif"), Nif(name, mesh, p.Bone, p.Slot, "textures\\sclooks\\s" + p.Slot + ".dds", false, p.Clear, p.Heel, p.Sliders ? "sclooks\\s" + p.Slot + ".tri" : null));
            if (p.Sliders) File.WriteAllBytes(Path.Combine(meshes, "s" + p.Slot + ".tri"), Tri(name, "SCLooksWide", mesh));
            uint slots = 1u << (p.Slot - 30), addon = OURS | (uint)(0x800 + p.Slot), armour = OURS | (uint)(0x900 + p.Slot);
            var a = new W().Z("EDID", name + "AA").Sub("BOD2", new W().U32(slots).U32(2)).Sub("RNAM", new W().U32(EVERY_RACE)).Sub("DNAM", new W().U8(5).U8(5).U8(0).U8(0).U16(0).U8(0).U8(0).F(0)).Z("MOD2", file).Z("MOD3", file);
            foreach (var race in RACES) a.Sub("MODL", new W().U32(race));
            addons.Raw(Record("ARMA", 0, addon, a));
            armours.Raw(Record("ARMO", 0, armour, new W().Z("EDID", name).Sub("OBND", new W().U32(0).U32(0).U32(0)).Z("FULL", "Test piece, slot " + p.Slot).Sub("BOD2", new W().U32(slots).U32(2)).Sub("RNAM", new W().U32(EVERY_RACE))
                .Z("DESC", "").Sub("MODL", new W().U32(addon)).Sub("DATA", new W().U32(1).F(0)).Sub("DNAM", new W().U32(0))));
            said.Add(string.Format("{0:X6} {1}: {2} points{3}{4}{5}", armour & 0xFFFFFF, name, mesh.Points.Count, p.Clear ? ", see-through" : "", p.Sliders ? ", slider SCLooksWide" : "", p.Heel != 0 ? ", heel " + p.Heel : ""));
        }
        // hair of many points, for a man and a woman
        for (int female = 0; female < 2; female++)
        {
            string name = female == 1 ? "SCLooksHairF" : "SCLooksHairM"; uint id = OURS | (uint)(0x9F0 + female);
            var mesh = Mesh.Box(0, 0, 3, 9, 9, 9, 48);
            File.WriteAllBytes(Path.Combine(meshes, name + ".nif"), Nif(name, mesh, "NPC Head [Head]", 131, "textures\\sclooks\\hair.dds", true, false, 0, null));
            hairs.Raw(Record("HDPT", 0, id, new W().Z("EDID", name).Z("FULL", "Test hair").Z("MODL", "sclooks\\" + name + ".nif").Sub("DATA", new W().U8(1 | (female == 1 ? 4 : 2))).Sub("PNAM", new W().U32(3)).Sub("RNAM", new W().U32(PEOPLE))));
            said.Add(string.Format("{0:X6} {1}: {2} points", id & 0xFFFFFF, name, mesh.Points.Count));
        }
        var inside = Group("HDPT", hairs); var worn = Group("ARMO", armours); var parts = Group("ARMA", addons);
        var head = new W().Sub("HEDR", new W().F(1.7f).U32((uint)records).U32(0xA00)).Z("CNAM", "SkyrimCoop").Z("SNAM", "Test clothes. Not for play.").Z("MAST", "Skyrim.esm").Sub("DATA", new W().U32(0).U32(0));
        File.WriteAllBytes(Path.Combine(a_into, "SCLooks.esp"), new W().Raw(Record("TES4", 0x200, 0, head)).Raw(inside).Raw(worn).Raw(parts).Bytes());
        return said.ToArray();
    }
}
