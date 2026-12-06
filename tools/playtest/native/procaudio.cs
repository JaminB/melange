// procaudio: capture the audio of ONE process (and its children) with WASAPI process loopback
// (AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK, Windows 10 2004+). Two game instances' sound never mixes, whatever the
// speakers play. Compiled by `pt audio` with the .NET Framework csc.exe (C# 5) into tools/playtest/bin/procaudio.exe.
//
//   procaudio.exe <pid> <seconds> <out.wav> [--exclude]
//
// stdout: one JSON line {"event":"started",...} when capture runs, then one final JSON line with the result:
//   {"ok":true,"pid":..,"rate":44100,"channels":2,"bits":16,"seconds":..,"frames":..,"peak":0..1,"rms":..,"rmsDb":..,
//    "perSecond":[{"s":0,"rms":0.0123,"db":-38.2,"peak":0.2,"frames":44100},..]}
// The WAV is 44.1 kHz 16-bit stereo on the wall clock, padded with silence (a silent process produces no packets).
// rms per second is taken over the whole second (a short burst in a quiet second still shows, lower); rmsActive over the
// frames that arrived.
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Diagnostics;
using System.Globalization;

static class Native
{
    [DllImport("Mmdevapi.dll", ExactSpelling = true, PreserveSig = false)]
    public static extern void ActivateAudioInterfaceAsync(
        [MarshalAs(UnmanagedType.LPWStr)] string deviceInterfacePath, ref Guid riid, IntPtr activationParams,
        IActivateAudioInterfaceCompletionHandler handler, out IActivateAudioInterfaceAsyncOperation op);
    [DllImport("kernel32.dll")] public static extern uint WaitForSingleObject(IntPtr h, uint ms);
    [DllImport("kernel32.dll")] public static extern IntPtr CreateEvent(IntPtr a, bool manual, bool initial, string name);
}

[ComImport, Guid("41D949AB-9862-444A-80F6-C261334DA5EB"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IActivateAudioInterfaceCompletionHandler { void ActivateCompleted(IActivateAudioInterfaceAsyncOperation op); }

[ComImport, Guid("72A22D78-CDE4-431D-B8CC-843A71199B6D"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IActivateAudioInterfaceAsyncOperation
{
    void GetActivateResult(out int hr, [MarshalAs(UnmanagedType.IUnknown)] out object iface);
}

[ComImport, Guid("94EA2B94-E9CC-49E0-C0FF-EE64CA8F5B90"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IAgileObject { }

[StructLayout(LayoutKind.Sequential)]
struct WAVEFORMATEX { public ushort wFormatTag, nChannels; public uint nSamplesPerSec, nAvgBytesPerSec; public ushort nBlockAlign, wBitsPerSample, cbSize; }

[ComImport, Guid("1CB9AD4C-DBFA-4c32-B178-C2F568A703B2"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IAudioClient
{
    [PreserveSig] int Initialize(int shareMode, uint streamFlags, long bufferDuration, long periodicity, ref WAVEFORMATEX format, IntPtr sessionGuid);
    [PreserveSig] int GetBufferSize(out uint frames);
    [PreserveSig] int GetStreamLatency(out long latency);
    [PreserveSig] int GetCurrentPadding(out uint padding);
    [PreserveSig] int IsFormatSupported(int shareMode, ref WAVEFORMATEX format, out IntPtr closest);
    [PreserveSig] int GetMixFormat(out IntPtr format);
    [PreserveSig] int GetDevicePeriod(out long defaultPeriod, out long minPeriod);
    [PreserveSig] int Start();
    [PreserveSig] int Stop();
    [PreserveSig] int Reset();
    [PreserveSig] int SetEventHandle(IntPtr eventHandle);
    [PreserveSig] int GetService(ref Guid riid, [MarshalAs(UnmanagedType.IUnknown)] out object service);
}

[ComImport, Guid("C8ADBD64-E71E-48a0-A4DE-185C395CD317"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IAudioCaptureClient
{
    [PreserveSig] int GetBuffer(out IntPtr data, out uint frames, out uint flags, out ulong devicePosition, out ulong qpcPosition);
    [PreserveSig] int ReleaseBuffer(uint frames);
    [PreserveSig] int GetNextPacketSize(out uint frames);
}

[StructLayout(LayoutKind.Sequential)]
struct PROPVARIANT_BLOB { public ushort vt, r1, r2, r3; public uint cbSize; public IntPtr pBlobData; }

class Handler : IActivateAudioInterfaceCompletionHandler, IAgileObject
{
    public ManualResetEvent Done = new ManualResetEvent(false);
    public int Hr = -1;
    public object Client;
    public void ActivateCompleted(IActivateAudioInterfaceAsyncOperation op)
    {
        try { op.GetActivateResult(out Hr, out Client); } catch (Exception e) { Hr = e.HResult; }
        Done.Set();
    }
}

static class Program
{
    const int Rate = 44100, Channels = 2, Bits = 16;
    static string J(double d) { return double.IsNaN(d) || double.IsInfinity(d) ? "null" : d.ToString("0.#####", CultureInfo.InvariantCulture); }
    static double Db(double rms) { return rms <= 0.0 ? -120.0 : Math.Max(-120.0, 20.0 * Math.Log10(rms)); }

    [MTAThread]
    static int Main(string[] args)
    {
        if (args.Length < 3) { Console.WriteLine("{\"ok\":false,\"error\":\"usage: procaudio <pid> <seconds> <out.wav> [--exclude]\"}"); return 2; }
        int pid; double seconds;
        if (!int.TryParse(args[0], out pid) || !double.TryParse(args[1], NumberStyles.Float, CultureInfo.InvariantCulture, out seconds) || seconds <= 0)
        { Console.WriteLine("{\"ok\":false,\"error\":\"bad pid or seconds\"}"); return 2; }
        string wav = args[2];
        bool exclude = args.Length > 3 && args[3] == "--exclude";
        try { return Run(pid, seconds, wav, exclude); }
        catch (Exception e)
        {
            Console.WriteLine("{\"ok\":false,\"error\":\"" + e.GetType().Name + ": " + e.Message.Replace("\\", "/").Replace("\"", "'").Replace("\r", " ").Replace("\n", " ") + "\"}");
            return 1;
        }
    }

    static int Run(int pid, double seconds, string wavPath, bool exclude)
    {
        // AUDIOCLIENT_ACTIVATION_PARAMS { type = PROCESS_LOOPBACK (1); TargetProcessId; mode = INCLUDE (0) | EXCLUDE (1) tree }
        IntPtr prm = Marshal.AllocHGlobal(12);
        Marshal.WriteInt32(prm, 0, 1); Marshal.WriteInt32(prm, 4, pid); Marshal.WriteInt32(prm, 8, exclude ? 1 : 0);
        PROPVARIANT_BLOB pv = new PROPVARIANT_BLOB(); pv.vt = 65; /* VT_BLOB */ pv.cbSize = 12; pv.pBlobData = prm;
        IntPtr pvp = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(PROPVARIANT_BLOB)));
        Marshal.StructureToPtr(pv, pvp, false);

        Handler h = new Handler();
        IActivateAudioInterfaceAsyncOperation op;
        Guid iidClient = typeof(IAudioClient).GUID;
        Native.ActivateAudioInterfaceAsync("VAD\\Process_Loopback", ref iidClient, pvp, h, out op);
        if (!h.Done.WaitOne(10000)) throw new Exception("activation did not complete in 10 s");
        if (h.Hr < 0 || h.Client == null) throw new Exception("activation failed, hr 0x" + h.Hr.ToString("X8") + " (does pid " + pid + " exist? Windows 10 2004+ is needed)");
        IAudioClient client = (IAudioClient)h.Client;

        WAVEFORMATEX fmt = new WAVEFORMATEX();
        fmt.wFormatTag = 1; fmt.nChannels = Channels; fmt.nSamplesPerSec = Rate; fmt.wBitsPerSample = Bits;
        fmt.nBlockAlign = (ushort)(Channels * Bits / 8); fmt.nAvgBytesPerSec = (uint)(Rate * fmt.nBlockAlign); fmt.cbSize = 0;
        // AUDCLNT_STREAMFLAGS_LOOPBACK | EVENTCALLBACK | AUTOCONVERTPCM | SRC_DEFAULT_QUALITY
        uint flagsInit = 0x00020000u | 0x00040000u | 0x80000000u | 0x08000000u;
        int hr = client.Initialize(0, flagsInit, 2000000, 0, ref fmt, IntPtr.Zero);
        if (hr < 0) throw new Exception("Initialize failed, hr 0x" + hr.ToString("X8"));
        IntPtr ev = Native.CreateEvent(IntPtr.Zero, false, false, null);
        hr = client.SetEventHandle(ev);
        if (hr < 0) throw new Exception("SetEventHandle failed, hr 0x" + hr.ToString("X8"));
        Guid iidCap = typeof(IAudioCaptureClient).GUID;
        object capObj;
        hr = client.GetService(ref iidCap, out capObj);
        if (hr < 0) throw new Exception("GetService(capture) failed, hr 0x" + hr.ToString("X8"));
        IAudioCaptureClient cap = (IAudioCaptureClient)capObj;

        int total = (int)Math.Ceiling(seconds);
        long targetFrames = (long)(seconds * Rate);
        double[] sumSq = new double[total + 1]; long[] frames = new long[total + 1]; double[] peak = new double[total + 1];
        MemoryStream pcm = new MemoryStream();
        long written = 0;
        byte[] buf = new byte[65536];

        hr = client.Start();
        if (hr < 0) throw new Exception("Start failed, hr 0x" + hr.ToString("X8"));
        Stopwatch sw = Stopwatch.StartNew();
        Console.WriteLine("{\"event\":\"started\",\"pid\":" + pid + ",\"rate\":" + Rate + "}");
        Console.Out.Flush();

        while (sw.Elapsed.TotalSeconds < seconds)
        {
            Native.WaitForSingleObject(ev, 100);
            uint next;
            while (cap.GetNextPacketSize(out next) >= 0 && next > 0)
            {
                IntPtr data; uint n, flags; ulong dp, qp;
                if (cap.GetBuffer(out data, out n, out flags, out dp, out qp) < 0) break;
                int bytes = (int)n * Channels * Bits / 8;
                int sec = Math.Min(total - 1, (int)sw.Elapsed.TotalSeconds);
                // the silence before this packet: keep the WAV on the wall clock
                long expect = (long)(sw.Elapsed.TotalSeconds * Rate) - n;
                while (written < expect && written < targetFrames)
                {
                    long gap = Math.Min(expect - written, 4096);
                    byte[] z = new byte[gap * 4]; pcm.Write(z, 0, z.Length); written += gap;
                }
                if (written < targetFrames)
                {
                    if (bytes > buf.Length) buf = new byte[bytes];
                    if ((flags & 2) != 0) Array.Clear(buf, 0, bytes); else Marshal.Copy(data, buf, 0, bytes);
                    for (int i = 0; i + 1 < bytes; i += 2)
                    {
                        double v = (short)(buf[i] | (buf[i + 1] << 8)) / 32768.0;
                        sumSq[sec] += v * v; double a = Math.Abs(v); if (a > peak[sec]) peak[sec] = a;
                    }
                    frames[sec] += n;
                    pcm.Write(buf, 0, bytes); written += n;
                }
                cap.ReleaseBuffer(n);
            }
        }
        client.Stop();
        while (written < targetFrames) { long gap = Math.Min(targetFrames - written, 4096); byte[] z = new byte[gap * 4]; pcm.Write(z, 0, z.Length); written += gap; }

        using (FileStream fs = new FileStream(wavPath, FileMode.Create, FileAccess.Write))
        using (BinaryWriter w = new BinaryWriter(fs))
        {
            int dataLen = (int)pcm.Length;
            w.Write(Encoding.ASCII.GetBytes("RIFF")); w.Write(36 + dataLen); w.Write(Encoding.ASCII.GetBytes("WAVEfmt "));
            w.Write(16); w.Write((short)1); w.Write((short)Channels); w.Write(Rate); w.Write(Rate * Channels * Bits / 8); w.Write((short)(Channels * Bits / 8)); w.Write((short)Bits);
            w.Write(Encoding.ASCII.GetBytes("data")); w.Write(dataLen); w.Write(pcm.ToArray());
        }

        StringBuilder sb = new StringBuilder();
        double totSq = 0; long totFrames = 0; double totPeak = 0;
        sb.Append("{\"ok\":true,\"pid\":" + pid + ",\"rate\":" + Rate + ",\"channels\":" + Channels + ",\"bits\":" + Bits + ",\"seconds\":" + J(seconds) + ",\"frames\":" + written + ",\"wav\":\"" + wavPath.Replace("\\", "/") + "\",\"perSecond\":[");
        for (int s = 0; s < total; s++)
        {
            long samples = frames[s] * Channels;
            double rmsActive = samples > 0 ? Math.Sqrt(sumSq[s] / samples) : 0.0;
            double rmsSec = Math.Sqrt(sumSq[s] / ((double)Rate * Channels));
            totSq += sumSq[s]; totFrames += frames[s]; if (peak[s] > totPeak) totPeak = peak[s];
            if (s > 0) sb.Append(",");
            sb.Append("{\"s\":" + s + ",\"rms\":" + J(rmsSec) + ",\"db\":" + J(Db(rmsSec)) + ",\"rmsActive\":" + J(rmsActive) + ",\"peak\":" + J(peak[s]) + ",\"frames\":" + frames[s] + "}");
        }
        double allRms = Math.Sqrt(totSq / Math.Max(1.0, seconds * Rate * Channels));
        sb.Append("],\"peak\":" + J(totPeak) + ",\"rms\":" + J(allRms) + ",\"rmsDb\":" + J(Db(allRms)) + ",\"packetFrames\":" + totFrames + "}");
        Console.WriteLine(sb.ToString());
        return 0;
    }
}
