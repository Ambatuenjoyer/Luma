using System;
using System.Runtime.InteropServices;
using SharpDX.DXGI;
using Device = SharpDX.Direct3D11.Device;
namespace GoveeDreamView
{
    internal static class HdrCapture
    {
        // IDXGIOutput5::DuplicateOutput1, using native ABI to avoid wrapper overload differences.
        [UnmanagedFunctionPointer(CallingConvention.StdCall)]
        private delegate int Duplicate(IntPtr self, IntPtr device, uint flags, uint count, [In] int[] formats, out IntPtr result);
        [UnmanagedFunctionPointer(CallingConvention.StdCall)]
        private delegate int GetDesc(IntPtr self, out OutputDesc desc);
        [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)]
        private struct OutputDesc {
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst=32)] public string Name;
            public int Left,Top,Right,Bottom,Attached,Rotation;
            public IntPtr Monitor;
            public uint Bits, ColorSpace;
            public float Rx,Ry,Gx,Gy,Bx,By,Wx,Wy,Min,Max,Full;
        }
        private static IntPtr Slot(IntPtr p,int index) => Marshal.ReadIntPtr(Marshal.ReadIntPtr(p), index*IntPtr.Size);
        public static bool IsHdr(Output output) {
            var id=new Guid("068346e8-aaec-4b84-add7-137f513f77a1");
            IntPtr p;
            if(Marshal.QueryInterface(output.NativePointer,ref id,out p)<0) return false;
            try { OutputDesc d; var fn=(GetDesc)Marshal.GetDelegateForFunctionPointer(Slot(p,27),typeof(GetDesc)); return fn(p,out d)>=0 && d.ColorSpace==12; }
            finally { Marshal.Release(p); }
        }
        public static OutputDuplication Open(Output output,Device device) {
            var id=new Guid("80a07424-ab52-42eb-833c-0c42fd282d98"); IntPtr p;
            if(Marshal.QueryInterface(output.NativePointer,ref id,out p)<0) return null;
            try {
                var fn=(Duplicate)Marshal.GetDelegateForFunctionPointer(Slot(p,26),typeof(Duplicate));
                IntPtr result; int hr=fn(p,device.NativePointer,0,2,new[]{10,87},out result);
                if(hr<0) { Log.Write("DuplicateOutput1 failed: 0x"+hr.ToString("X8")); return null; }
                return new OutputDuplication(result);
            } finally { Marshal.Release(p); }
        }
        private static readonly float[] HalfTable=BuildTable();
        private static float[] BuildTable() {
            var a=new float[65536];
            for(int i=0;i<a.Length;i++) { int e=(i>>10)&31,m=i&1023; double v=e==31?0:e==0?m*Math.Pow(2,-24):(1+m/1024.0)*Math.Pow(2,e-15); a[i]=(float)((i&32768)!=0?-v:v); }
            return a;
        }
        public static float Half(int value) => HalfTable[value&65535];
        private static byte Encode(double x) { x=Math.Max(0,Math.Min(1,x)); return (byte)Math.Round(255*(x<=.0031308?12.92*x:1.055*Math.Pow(x,1/2.4)-.055)); }
        public static void Map(double r,double g,double b,bool hdr,double whiteNits,byte[] grid,int i) {
            double white=hdr?whiteNits/80.0:1.0; r/=white;g/=white;b/=white;
            double y=.2126*r+.7152*g+.0722*b;
            if(y<=0) { grid[i]=grid[i+1]=grid[i+2]=0;grid[i+3]=255;return; }
            // Preserve shadows; compress highlights smoothly above 0.65 reference white.
            double target=hdr && y>.65 ? .65+.35*(1-Math.Exp(-(y-.65)/.35)):Math.Min(1,y);
            double scale=target/y; r*=scale;g*=scale;b*=scale;
            // Move toward equal-luminance neutral only as far as required to fit LED gamut.
            double chroma=1;
            double min=Math.Min(r,Math.Min(g,b)), max=Math.Max(r,Math.Max(g,b));
            if(min<0) chroma=Math.Min(chroma,target/(target-min));
            if(max>1) chroma=Math.Min(chroma,(1-target)/(max-target));
            grid[i]=Encode(target+(b-target)*chroma);grid[i+1]=Encode(target+(g-target)*chroma);grid[i+2]=Encode(target+(r-target)*chroma);grid[i+3]=255;
        }
    }
}
