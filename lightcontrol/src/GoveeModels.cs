using System.Collections.Generic;
using System.Linq;

namespace GoveeDreamView
{
    // How many colours a light shows along its length. The lights do not tell it over the network, so this is what
    // others found out: the model list of govee-local-api (Apache 2.0). It only gives the first guess.
    internal static class GoveeModels
    {
        public const int Usual = 10;
        private static readonly Dictionary<int, string> Known = new Dictionary<int, string>
        {
            [2] = "H7093",
            [3] = "H60B1 H60B2 H60C1 H70B5",
            [4] = "H61F2 H7078",
            [5] = "H6042 H612F H808A",
            [6] = "H6088",
            [7] = "H16C0 H6076 H610E H610F",
            [8] = "H6072 H8072",
            [9] = "H705D H805C",
            [10] = "H6043 H6046 H6047 H612C H619A H619B H619C H619D H619E H61F5 H70C4 H70C5 H70C7 H70D1 H70D2 H80C5",
            [11] = "H60A4",
            [12] = "H6039 H6087 H6167 H61E5",
            [13] = "H607C H60A1",
            [14] = "H6640 H6641 H6671 H80A1",
            [15] = "H6048 H6069 H608B H6169 H616D H618A H618C H618E H618F H61B3 H61B8 H61D3 H61E6 H61F6 H7025 H7026 H702A H7039 H7052 H705E H705F H7076 H70A1 H70A3",
            [18] = "H6609",
            [20] = "H612D H70A2",
        };
        private static readonly Dictionary<string, int> Counts = Known.SelectMany(k => k.Value.Split(' ').Select(sku => new { sku, k.Key })).ToDictionary(x => x.sku, x => x.Key);
        public static int Segments(string sku) => Counts.TryGetValue(sku ?? "", out var n) ? n : Usual;
    }
}
