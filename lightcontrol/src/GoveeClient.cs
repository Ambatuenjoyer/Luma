using System;
using System.Net;
using System.Net.Sockets;
using System.Text;

namespace GoveeDreamView
{
    // Talks the Govee LAN "razer"/DreamView protocol (reverse-engineered, see README).
    //   control/stream  -> UDP :4003
    // Finding lights and asking for their state is up to LightHub.
    internal sealed class GoveeClient : IDisposable
    {
        private const int ControlPort = 4003;

        private readonly Socket _send;       // unicast control/stream socket
        private readonly IPEndPoint _device;

        public GoveeClient(string ip, int port = ControlPort)
        {
            _device = new IPEndPoint(IPAddress.Parse(ip), port);
            _send = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
        }

        // Into stream mode (razer/DreamView).
        public void EnterStream() => SendJson("{\"msg\":{\"cmd\":\"razer\",\"data\":{\"pt\":\"uwABsQEK\"}}}"); // BB 00 01 B1 01 0A

        // One colour for the whole light, by the documented LAN command.
        public void SetColor(byte r, byte g, byte b) =>
            SendJson("{\"msg\":{\"cmd\":\"colorwc\",\"data\":{\"color\":{\"r\":" + r + ",\"g\":" + g + ",\"b\":" + b + "},\"colorTemInKelvin\":0}}}");

        // Sets the strip's master brightness (0-100). Also usable live while streaming.
        public void SetBrightness(int value) =>
            SendJson("{\"msg\":{\"cmd\":\"brightness\",\"data\":{\"value\":" + value + "}}}");

        // Powers the whole device on/off (not the same as stream mode: Deactivate only exits DreamView,
        // which leaves the strip lit on its last scene).
        public void Power(bool on) =>
            SendJson("{\"msg\":{\"cmd\":\"turn\",\"data\":{\"value\":" + (on ? 1 : 0) + "}}}");

        // Leaving stream mode takes the strip about 100 ms: it drops a command sent sooner (power-off
        // lost 29/30 with no wait).
        public void Deactivate()
        {
            try { SendJson("{\"msg\":{\"cmd\":\"razer\",\"data\":{\"pt\":\"uwABsQAL\"}}}"); } // BB 00 01 B1 00 0B
            catch { /* best effort on shutdown */ }
            System.Threading.Thread.Sleep(150);
        }

        // rgb = N*3 bytes (R,G,B per zone). Builds the razer colour packet, base64s it, wraps in JSON.
        public void SendColors(byte[] rgb, int segments)
        {
            if (segments < 1 || segments > 84 || rgb == null || rgb.Length != segments * 3)
                throw new ArgumentException("Invalid segment payload (1–84 RGB segments required).");
            // header: BB 00 <len> B0 <stretch> <segments> + RGB... + XOR checksum
            // <len> is the payload length = stretch(1) + segments(1) + RGB(3N) = 2 + rgb.Length.
            // The device validates this; a wrong value makes it silently drop the packet.
            var packet = new byte[6 + rgb.Length + 1];
            packet[0] = 0xBB;
            packet[1] = 0x00;
            packet[2] = (byte)(2 + rgb.Length);
            packet[3] = 0xB0;
            packet[4] = 0x00; // a colour per segment, not stretched
            packet[5] = (byte)segments;
            Buffer.BlockCopy(rgb, 0, packet, 6, rgb.Length);
            byte chk = 0;
            for (int i = 0; i < packet.Length - 1; i++) chk ^= packet[i];
            packet[packet.Length - 1] = chk;

            var pt = Convert.ToBase64String(packet);
            SendJson("{\"msg\":{\"cmd\":\"razer\",\"data\":{\"pt\":\"" + pt + "\"}}}");
        }

        private void SendJson(string json)
        {
            var data = Encoding.UTF8.GetBytes(json);
            _send.SendTo(data, _device);
        }

        public void Dispose() => _send.Dispose();
    }
}
