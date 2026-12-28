using System;
namespace GoveeDreamView
{
    internal static class SpatialBlend
    {
        // Interpolate between the centers of the three vertical screen regions.
        // Blend in linear light to avoid artificial dark seams between colours.
        private static double Decode(double x) => x <= 0.04045 ? x/12.92 : Math.Pow((x+0.055)/1.055, 2.4);
        private static double Encode(double x) => x <= 0.0031308 ? 12.92*x : 1.055*Math.Pow(x, 1/2.4)-0.055;
        public static void Interpolate(byte[] grid, int start, int rows, double y, byte[] output, int offset)
        {
            double pos = Math.Max(0, Math.Min(rows-1, rows*y-0.5));
            int a = (int)Math.Floor(pos), b = Math.Min(rows-1,a+1);
            double t = pos-a;
            for (int k=0;k<3;k++)
            {
                double x = Decode(grid[start+a*3+k]/255.0);
                double z = Decode(grid[start+b*3+k]/255.0);
                output[offset+k] = (byte)Math.Round(255*Math.Max(0,Math.Min(1,Encode(x*(1-t)+z*t))));
            }
        }
    }
}
