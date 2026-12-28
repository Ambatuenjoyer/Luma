using System;

namespace GoveeDreamView
{
    // Horizontal-only crop, based on the existing raw BGRA sampling grid.
    internal sealed class PillarboxDetector
    {
        private int confirmed, pending = -1;
        private long since, last = -1000;
        public double Update(byte[] bits, int w, int h, long now)
        {
            if (now - last < 200) return (double)confirmed / w;
            last = now;
            int left = 0, right = 0, bright = 0;
            bool[] dark = new bool[w];
            for (int x = 0; x < w; x++)
            {
                int count = 0;
                for (int y = 0; y < h; y++)
                {
                    int i = (y*w+x)*4;
                    if (Math.Max(bits[i], Math.Max(bits[i+1], bits[i+2])) > 8) { count++; bright++; }
                }
                dark[x] = count <= h * 0.02;
            }
            // Black or nearly black scenes cannot establish a new boundary.
            if (bright < w*h*0.05) { pending = -1; return (double)confirmed/w; }
            while (left < w && dark[left]) left++;
            while (right < w && dark[w-1-right]) right++;
            int tolerance = Math.Max(1, (int)Math.Round(w*0.01));
            int candidate;
            if (left <= tolerance && right <= tolerance) candidate = 0;
            else if (Math.Abs(left-right) <= tolerance && Math.Min(left,right) >= 2 && left+right < w*0.65)
                candidate = Math.Min(left,right);
            else { pending = -1; return (double)confirmed/w; }
            if (Math.Abs(candidate-confirmed) <= (confirmed == 0 || candidate == 0 ? 0 : tolerance))
            { pending = -1; return (double)confirmed/w; }
            if (pending < 0 || Math.Abs(candidate-pending) > tolerance || (candidate == 0) != (pending == 0))
            { pending = candidate; since = now; }
            else if (now-since >= (candidate < confirmed ? 1000 : 2000))
            { confirmed = candidate; pending = -1; }
            return (double)confirmed/w;
        }
    }
}
