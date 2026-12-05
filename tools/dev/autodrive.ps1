# autodrive.ps1 [-Seconds n] [-Mode car|robot] [-Gain g] [-NoBrake] [-Log path] [-Csv path]
# Test driver for the races: steers on the race guidance's own aim only, as a player would by
# ear. Needs the game started with KAKAROT_TEST_PAD=1 (and KAKAROT_SPEECH_TRANSCRIPT=1 for the
# robot's "Para"/"Salta"); start it once the race is on screen. The game takes pad input only
# while its window has focus. Records the track to a CSV
# (t, target, x, y, z, aim x, y, z, pan, forward). See the race minigame note, last section.
param([int]$Seconds = 240, [string]$Mode = 'car', [double]$Gain = 1.6, [switch]$NoBrake,
      [string]$Log = (Join-Path ($env:KAKAROT_GAME ?? 'D:\games\steam\steamapps\common\DRAGON BALL Z KAKAROT') 'KakarotAccess\Logs\KakarotAccess.Reloaded.log'),
      [string]$Csv = (Join-Path $env:TEMP 'autodrive.csv'))
if (-not ('KakarotAutoDrive' -as [type])) {
Add-Type @'
using System; using System.Runtime.InteropServices; using System.Threading; using System.IO; using System.Globalization;
public static class KakarotAutoDrive {
  [DllImport("kernel32.dll", CharSet=CharSet.Unicode)] static extern IntPtr OpenFileMappingW(uint access, bool inherit, string name);
  [DllImport("kernel32.dll")] static extern IntPtr MapViewOfFile(IntPtr h, uint access, uint hi, uint lo, UIntPtr size);
  static float F(IntPtr v, int offset) { return BitConverter.ToSingle(BitConverter.GetBytes(Marshal.ReadInt32(v, offset)), 0); }
  public static string Run(int seconds, bool car, double gain, string csv, bool brake, string log) {
    IntPtr h = OpenFileMappingW(0x6, false, "Local\\KakarotAccessTestPad");
    if (h == IntPtr.Zero) return "no test pad section (KAKAROT_TEST_PAD=1?)";
    IntPtr v = MapViewOfFile(h, 0x6, 0, 0, (UIntPtr)64);
    var w = new StreamWriter(csv); var inv = CultureInfo.InvariantCulture;
    w.WriteLine("t,target,x,y,z,ax,ay,az,pan,forward");
    var start = DateTime.UtcNow; uint lastSeq = 0; int fresh = 0; DateTime lastAim = start;
    var logFile = new FileStream(log, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
    logFile.Seek(0, SeekOrigin.End); var reader = new StreamReader(logFile);
    DateTime haltUntil = start, jumpUntil = start; int jumps = 0;
    while ((DateTime.UtcNow - start).TotalSeconds < seconds) {
      uint seq = (uint)Marshal.ReadInt32(v, 20);
      int target = Marshal.ReadInt32(v, 24);
      float pan = F(v, 28), fwd = F(v, 32);
      var p = new float[6]; for (int i = 0; i < 6; i++) p[i] = F(v, 36 + 4 * i);
      if (seq != lastSeq) {
        lastSeq = seq; lastAim = DateTime.UtcNow; fresh++;
        w.WriteLine(string.Format(inv, "{0:F2},{1},{2:F0},{3:F0},{4:F0},{5:F0},{6:F0},{7:F0},{8:F2},{9:F2}",
          (DateTime.UtcNow - start).TotalSeconds, target, p[0], p[1], p[2], p[3], p[4], p[5], pan, fwd));
      }
      string said;
      while ((said = reader.ReadLine()) != null) {
        // A player stops on "Para" and jumps on "Salta"; a late stop walks back in.
        if (said.Contains("said  Para") || said.Contains("said! Para")) haltUntil = DateTime.UtcNow.AddMilliseconds(2500);
        if (said.Contains("said  Salta") || said.Contains("said! Salta")) { haltUntil = DateTime.UtcNow; jumpUntil = DateTime.UtcNow.AddMilliseconds(250); jumps++; }
        if (said.Contains("De vuelta en la ruta")) haltUntil = DateTime.UtcNow;
      }
      bool live = target != 0 && (DateTime.UtcNow - lastAim).TotalMilliseconds < 1500;
      short lx = 0, ly = 0; byte rt = 0, lt = 0;
      if (live) {
        double steer = Math.Max(-1, Math.Min(1, pan * gain));
        if (fwd < 0) steer = pan >= 0 ? 1 : -1;
        if (car) {
          lx = (short)(steer * 32000); rt = 255;
          double dist = Math.Sqrt((p[3] - p[0]) * (p[3] - p[0]) + (p[4] - p[1]) * (p[4] - p[1])) / 100;
          if (brake && dist < 100 && fwd < 0.6) { rt = 0; if (fwd < 0.2) lt = 255; }
        } else if (DateTime.UtcNow >= haltUntil) {
          double a = Math.Atan2(pan, fwd); lx = (short)(Math.Sin(a) * 32000); ly = (short)(Math.Cos(a) * 32000);
        }
      }
      uint packet = (uint)Marshal.ReadInt32(v, 4) + 1;
      Marshal.WriteInt16(v, 8, (short)(DateTime.UtcNow < jumpUntil ? 0x1000 : 0));
      Marshal.WriteByte(v, 10, lt); Marshal.WriteByte(v, 11, rt);
      Marshal.WriteInt16(v, 12, lx); Marshal.WriteInt16(v, 14, ly); Marshal.WriteInt16(v, 16, 0); Marshal.WriteInt16(v, 18, 0);
      Marshal.WriteInt32(v, 4, (int)packet); Marshal.WriteInt32(v, 0, 0x4441504B);
      Thread.Sleep(33);
    }
    Marshal.WriteInt16(v, 8, 0); Marshal.WriteInt16(v, 12, 0); Marshal.WriteInt16(v, 14, 0);
    Marshal.WriteByte(v, 10, 0); Marshal.WriteByte(v, 11, 0);
    Marshal.WriteInt32(v, 4, Marshal.ReadInt32(v, 4) + 1);
    w.Close();
    return "done, " + fresh + " aim updates, " + jumps + " jumps";
  }
}
'@
}
[KakarotAutoDrive]::Run($Seconds, $Mode -eq 'car', $Gain, $Csv, (-not $NoBrake), (Resolve-Path $Log).Path)
