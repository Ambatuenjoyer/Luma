using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

namespace GoveeDreamView
{
    // The large icon in a program's own file, as a picture for the tablet.
    internal static class ProgramIcon
    {
        [DllImport("kernel32.dll")] private static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
        [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr handle);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] private static extern bool QueryFullProcessImageNameW(IntPtr process, int flags, StringBuilder name, ref int size);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern uint PrivateExtractIconsW(string file, int index, int width, int height, IntPtr[] icons, uint[] ids, uint count, uint flags);
        [DllImport("user32.dll")] private static extern bool DestroyIcon(IntPtr icon);

        public static string Read(int pid)
        {
            // The smallest right there is. It also works for programs that run as administrator.
            var process = OpenProcess(0x1000, false, pid);
            if (process == IntPtr.Zero) return null;
            var path = new StringBuilder(1024);
            int size = path.Capacity;
            bool known = QueryFullProcessImageNameW(process, 0, path, ref size);
            CloseHandle(process);
            if (!known) return null;
            var icons = new IntPtr[1];
            if (PrivateExtractIconsW(path.ToString(), 0, 256, 256, icons, new uint[1], 1, 0) == 0 || icons[0] == IntPtr.Zero) return null;
            try
            {
                using var icon = Icon.FromHandle(icons[0]);
                using var picture = icon.ToBitmap();
                using var data = new MemoryStream();
                picture.Save(data, ImageFormat.Png);
                // The pipe carries half a megabyte.
                return data.Length > 300000 ? null : Convert.ToBase64String(data.ToArray());
            }
            finally { DestroyIcon(icons[0]); }
        }
    }
}
