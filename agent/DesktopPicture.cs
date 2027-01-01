using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Windows.Forms;

namespace GoveeDreamView
{
    // The desktop's background as a tablet can show it. Of a picture across all monitors only the main monitor's part.
    internal static class DesktopPicture
    {
        private static readonly string Copy = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Luma", "core", "wallpaper.jpg");
        private static readonly object gate = new object();
        private static string made;

        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern bool SystemParametersInfoW(uint action, uint size, StringBuilder value, uint flags);

        private static string Find()
        {
            var path = new StringBuilder(1024);
            if (!SystemParametersInfoW(0x73, (uint)path.Capacity, path, 0) || path.Length == 0) return null; // A plain colour.
            if (File.Exists(path.ToString())) return path.ToString();
            var windows = Kept; // The original can be gone. Windows goes on with its own copy.
            return File.Exists(windows) ? windows : null;
        }
        private static string Kept => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "Microsoft", "Windows", "Themes", "TranscodedWallpaper");

        private static bool Spans()
        {
            using var key = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(@"Control Panel\Desktop");
            return key?.GetValue("WallpaperStyle") as string == "22";
        }

        // Changes with the picture and with what part of it is seen. Null without a picture.
        public static string Id()
        {
            try
            {
                var path = Find();
                if (path == null) return null;
                var file = new FileInfo(path);
                var text = path + "|" + file.LastWriteTimeUtc.Ticks + "|" + file.Length + (Spans() ? "|" + Screen.PrimaryScreen.Bounds + SystemInformation.VirtualScreen : "");
                using var hash = SHA256.Create();
                return string.Concat(hash.ComputeHash(Encoding.UTF8.GetBytes(text)).Take(8).Select(b => b.ToString("x2")));
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is System.Security.SecurityException) { return null; }
        }

        // Writes wallpaper.jpg for Core and returns the id of the picture in it. It is too large for the pipe.
        public static string Save()
        {
            lock (gate)
            {
                var id = Id();
                if (id == null || id == made && File.Exists(Copy)) return id;
                using var picture = Open();
                var part = Spans() ? Part(picture.Size, Screen.PrimaryScreen.Bounds, SystemInformation.VirtualScreen) : new RectangleF(0, 0, picture.Width, picture.Height);
                float k = Math.Min(1, Math.Min(3840 / part.Width, 1600 / part.Height));
                using var small = new Bitmap(Math.Max(1, (int)(part.Width * k)), Math.Max(1, (int)(part.Height * k)), PixelFormat.Format24bppRgb);
                using (var g = Graphics.FromImage(small))
                {
                    g.InterpolationMode = InterpolationMode.HighQualityBicubic; g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                    g.DrawImage(picture, new RectangleF(0, 0, small.Width, small.Height), part, GraphicsUnit.Pixel);
                }
                using var quality = new EncoderParameters(1);
                quality.Param[0] = new EncoderParameter(System.Drawing.Imaging.Encoder.Quality, 88L);
                var next = Copy + ".tmp";
                small.Save(next, ImageCodecInfo.GetImageEncoders().First(c => c.FormatID == ImageFormat.Jpeg.Guid), quality);
                if (File.Exists(Copy)) File.Replace(next, Copy, null); else File.Move(next, Copy);
                return made = id;
            }
        }

        private static Bitmap Open()
        {
            try { return new Bitmap(Find()); }
            catch (ArgumentException) { return new Bitmap(Kept); } // A kind this cannot read, such as WebP. Windows' copy is a JPEG.
        }

        // Windows lets the picture cover all monitors together and cuts off what is too much, the same on both sides.
        internal static RectangleF Part(Size picture, Rectangle main, Rectangle all)
        {
            float k = Math.Max((float)all.Width / picture.Width, (float)all.Height / picture.Height);
            float left = (picture.Width - all.Width / k) / 2, top = (picture.Height - all.Height / k) / 2;
            return new RectangleF(left + (main.X - all.X) / k, top + (main.Y - all.Y) / k, main.Width / k, main.Height / k);
        }
    }
}
