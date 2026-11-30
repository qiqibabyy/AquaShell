// Usage: dotnet run --project tools/PinyinTableGen -- src/AquaShell/Assets/pinyin.bin
// Format: "PY1" | ushort syllableCount | syllables (ASCII, '\0' terminated) | ushort index per char U+4E00..U+9FFF (0 = none)
using System.Text;
using ToolGood.Words.Pinyin;

var output = args.Length > 0 ? args[0] : "pinyin.bin";
const int First = 0x4E00, Last = 0x9FFF;
var syllables = new List<string> { "" };
var index = new Dictionary<string, ushort> { [""] = 0 };
var table = new ushort[Last - First + 1];
for (int c = First; c <= Last; c++)
{
    var py = WordsHelper.GetPinyin(((char)c).ToString()).ToLowerInvariant();
    if (py.Length == 0 || !py.All(ch => ch is >= 'a' and <= 'z')) continue;
    if (!index.TryGetValue(py, out var id))
    {
        id = (ushort)syllables.Count;
        syllables.Add(py);
        index[py] = id;
    }
    table[c - First] = id;
}
using var bw = new BinaryWriter(File.Create(output));
bw.Write(Encoding.ASCII.GetBytes("PY1"));
bw.Write((ushort)syllables.Count);
foreach (var s in syllables) { bw.Write(Encoding.ASCII.GetBytes(s)); bw.Write((byte)0); }
foreach (var v in table) bw.Write(v);
Console.WriteLine($"{syllables.Count - 1} syllables, {table.Count(v => v != 0)} characters -> {output}");
