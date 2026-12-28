using System;
using System.Drawing;
using System.Runtime.InteropServices;
using SharpDX;
using SharpDX.DXGI;
using SharpDX.Direct3D11;
using Device = SharpDX.Direct3D11.Device;
using Resource = SharpDX.DXGI.Resource;

namespace GoveeDreamView
{
    // Desktop Duplication, on the adapter which owns the selected display.
    internal sealed class DxgiCapture : IDisposable
    {
        private readonly Rectangle bounds;
        private Device device;
        private OutputDuplication duplication;
        private Texture2D staging;
        private int width, height;
        private bool hdr;
        private Format format;
        private readonly double whiteNits;
        public DxgiCapture(Rectangle bounds, double whiteNits) { this.bounds = bounds; this.whiteNits = whiteNits; Open(); }

        private void Open()
        {
            try
            {
                using (var factory = new Factory1())
                {
                    foreach (var adapter in factory.Adapters1)
                    using (adapter)
                    {
                        foreach (var output in adapter.Outputs)
                        using (output)
                        {
                            var d = output.Description;
                            var r = d.DesktopBounds;
                            if (!d.IsAttachedToDesktop || r.Left != bounds.Left || r.Top != bounds.Top ||
                                r.Right != bounds.Right || r.Bottom != bounds.Bottom) continue;
                            if (d.Rotation != DisplayModeRotation.Identity && d.Rotation != DisplayModeRotation.Unspecified)
                                throw new NotSupportedException("DXGI capture currently requires a landscape, unrotated display.");
                            device = new Device(adapter, DeviceCreationFlags.BgraSupport);
                            hdr = HdrCapture.IsHdr(output);
                            if (hdr) duplication = HdrCapture.Open(output, device);
                            if (duplication == null)
                                using (var output1 = output.QueryInterface<Output1>())
                                    duplication = output1.DuplicateOutput(device);
                            width = bounds.Width; height = bounds.Height;
                            Log.Write("DXGI display HDR=" + hdr + "; reference white=" + whiteNits + " nits");
                            return;
                        }
                    }
                }
                throw new InvalidOperationException("DXGI output not found for selected monitor.");
            }
            catch { Dispose(); throw; }
        }

        public void Capture(byte[] grid, int gw, int gh)
        {
            if (duplication == null) Open();
            Resource frame = null;
            bool acquired = false;
            try
            {
                OutputDuplicateFrameInformation info;
                try { duplication.AcquireNextFrame(16, out info, out frame); acquired = true; }
                catch (SharpDXException ex) when (ex.ResultCode.Code == unchecked((int)0x887A0027))
                { return; } // WAIT_TIMEOUT: keep previous grid on unchanged desktop
                using (var texture = frame.QueryInterface<Texture2D>()) {
                    var d = texture.Description;
                    if (staging == null || format != d.Format || width != d.Width || height != d.Height) {
                        staging?.Dispose(); staging = null;
                        format = d.Format; width = d.Width; height = d.Height;
                        if (format != Format.R16G16B16A16_Float && format != Format.B8G8R8A8_UNorm)
                            throw new NotSupportedException("Unsupported DXGI capture format: " + format);
                        staging = new Texture2D(device, new Texture2DDescription {
                            Width=width, Height=height, MipLevels=1, ArraySize=1, Format=format,
                            SampleDescription=new SampleDescription(1,0), Usage=ResourceUsage.Staging,
                            BindFlags=BindFlags.None, CpuAccessFlags=CpuAccessFlags.Read, OptionFlags=ResourceOptionFlags.None });
                        Log.Write("DXGI actual format=" + format + (hdr && format != Format.R16G16B16A16_Float ? " (HDR fallback: no native tone mapping)" : ""));
                    }
                    device.ImmediateContext.CopyResource(texture, staging);
                }
                var mapped = device.ImmediateContext.MapSubresource(staging, 0, MapMode.Read, SharpDX.Direct3D11.MapFlags.None);
                try
                {
                    // Stratified sampling: 16 pixels per grid cell, no full-frame managed allocation.
                    for (int y = 0; y < gh; y++)
                    for (int x = 0; x < gw; x++)
                    {
                        double r = 0, g = 0, b = 0;
                        bool floating = format == Format.R16G16B16A16_Float;
                        for (int sy = 0; sy < 4; sy++)
                        for (int sx = 0; sx < 4; sx++)
                        {
                            int px = Math.Min(width - 1, (int)((x + (sx + 0.5)/4) * width/gw));
                            int py = Math.Min(height - 1, (int)((y + (sy + 0.5)/4) * height/gh));
                            int offset = py * mapped.RowPitch + px * (floating ? 8 : 4);
                            int p = Marshal.ReadInt32(mapped.DataPointer, offset);
                            if (floating) { r += HdrCapture.Half(p); g += HdrCapture.Half(p >> 16); b += HdrCapture.Half(Marshal.ReadInt16(mapped.DataPointer,offset+4)); }
                            else { b += p & 255; g += (p >> 8) & 255; r += (p >> 16) & 255; }
                        }
                        int i = (y * gw + x) * 4;
                        if (floating) HdrCapture.Map(r/16,g/16,b/16,hdr,whiteNits,grid,i);
                        else { grid[i] = (byte)(b/16); grid[i+1] = (byte)(g/16); grid[i+2] = (byte)(r/16); grid[i+3] = 255; }
                    }
                }
                finally { device.ImmediateContext.UnmapSubresource(staging, 0); }
            }
            catch (SharpDXException ex) when (ex.ResultCode.Code == unchecked((int)0x887A0026) || ex.ResultCode.Code == unchecked((int)0x887A0005) || ex.ResultCode.Code == unchecked((int)0x887A0007))
            {
                // Access lost / device removed / reset: rebuild on next capture.
                if (acquired) { try { duplication.ReleaseFrame(); } catch { } acquired = false; }
                frame?.Dispose(); frame = null;
                Dispose();
            }
            finally
            {
                frame?.Dispose();
                if (acquired) duplication.ReleaseFrame();
            }
        }
        public void Dispose()
        {
            staging?.Dispose(); staging = null;
            duplication?.Dispose(); duplication = null;
            device?.Dispose(); device = null;
        }
    }
}
