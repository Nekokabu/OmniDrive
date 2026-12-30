# switch_layer.ps1
#
# Switches the layer of a hybrid SACD without ejecting it, using the layer switch flag of
# READ DISC RAW (C0h). Requires OmniDrive firmware with SACD support.
#
#   powershell -ExecutionPolicy Bypass -File switch_layer.ps1 -Layer SACD [-Drive D:]
#   powershell -ExecutionPolicy Bypass -File switch_layer.ps1 -Layer CD   [-Drive D:]
#
# Only sends read commands. Nothing is written to the disc or the drive.

param(
    [Parameter(Mandatory = $true)][ValidateSet('SACD', 'CD')][string]$Layer,
    [string]$Drive = 'D:'
)

$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

public class SacdLogDrive : IDisposable
{
    [StructLayout(LayoutKind.Sequential)]
    struct Sptd
    {
        public ushort Length;
        public byte ScsiStatus, PathId, TargetId, Lun, CdbLength, SenseInfoLength, DataIn;
        public uint DataTransferLength, TimeOutValue;
        public IntPtr DataBuffer;
        public uint SenseInfoOffset;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 16)] public byte[] Cdb;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct SptdSense
    {
        public Sptd S;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 32)] public byte[] Sense;
    }

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern SafeFileHandle CreateFile(string name, uint access, uint share, IntPtr sa, uint disposition, uint flags, IntPtr template);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool DeviceIoControl(SafeFileHandle h, uint code, IntPtr inBuf, int inLen, IntPtr outBuf, int outLen, out int returned, IntPtr ov);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern int QueryDosDevice(string name, StringBuilder target, int max);

    SafeFileHandle handle;
    public byte Status, Key, Asc, Ascq;

    public static string DosTarget(string drive)
    {
        StringBuilder b = new StringBuilder(1024);
        return QueryDosDevice(drive, b, b.Capacity) == 0 ? "" : b.ToString();
    }

    // Returns 0 on success, otherwise the Windows error code
    public static int TryOpen(string path, uint share, out SacdLogDrive d)
    {
        d = null;
        SafeFileHandle h = CreateFile(path, 0xC0000000u, share, IntPtr.Zero, 3, 0, IntPtr.Zero);
        if (h.IsInvalid) return Marshal.GetLastWin32Error();
        d = new SacdLogDrive();
        d.handle = h;
        return 0;
    }

    public void Dispose() { if (handle != null) handle.Dispose(); }

    public byte[] Send(byte[] cdb, int length, uint timeout)
    {
        IntPtr data = Marshal.AllocHGlobal(Math.Max(length, 16) + 4096);
        int size = Marshal.SizeOf(typeof(SptdSense));
        IntPtr p = Marshal.AllocHGlobal(size);
        try
        {
            IntPtr aligned = new IntPtr((data.ToInt64() + 4095) & ~4095L);
            SptdSense q = new SptdSense();
            q.S.Length = (ushort)Marshal.SizeOf(typeof(Sptd));
            q.S.CdbLength = (byte)cdb.Length;
            q.S.SenseInfoLength = 32;
            q.S.DataIn = 1;
            q.S.DataTransferLength = (uint)length;
            q.S.TimeOutValue = timeout;
            q.S.DataBuffer = length > 0 ? aligned : IntPtr.Zero;
            q.S.SenseInfoOffset = (uint)Marshal.OffsetOf(typeof(SptdSense), "Sense").ToInt32();
            q.S.Cdb = new byte[16];
            Array.Copy(cdb, q.S.Cdb, cdb.Length);
            q.Sense = new byte[32];
            Marshal.StructureToPtr(q, p, false);
            int returned;
            if (!DeviceIoControl(handle, 0x4D014, p, size, p, size, out returned, IntPtr.Zero))
                throw new Exception("DeviceIoControl error " + Marshal.GetLastWin32Error());
            q = (SptdSense)Marshal.PtrToStructure(p, typeof(SptdSense));
            Status = q.S.ScsiStatus;
            Key = Asc = Ascq = 0;
            if (Status != 0) { Key = (byte)(q.Sense[2] & 15); Asc = q.Sense[12]; Ascq = q.Sense[13]; }
            byte[] r = new byte[Math.Min(length, (int)q.S.DataTransferLength)];
            if (r.Length > 0) Marshal.Copy(aligned, r, 0, r.Length);
            return r;
        }
        finally { Marshal.FreeHGlobal(p); Marshal.FreeHGlobal(data); }
    }

    public string Sense() { return String.Format("{0:X2} {1:X}/{2:X2}/{3:X2}", Status, Key, Asc, Ascq); }
}
'@

function Hex($b) { if ($b.Length -eq 0) { return '' }; return ($b | ForEach-Object { '{0:X2}' -f $_ }) -join ' ' }

function Num($b, [int]$at, [int]$n) {
    $v = [uint64]0
    for ($i = 0; $i -lt $n; $i++) { $v = $v * 256 + [uint64]$b[$at + $i] }
    return $v
}


function Show-State([string]$title) {
    for ($i = 0; $i -lt 60; $i++) {
        $null = $d.Send([byte[]](0, 0, 0, 0, 0, 0), 0, 30)
        if ($d.Status -eq 0) { break }
        Start-Sleep -Seconds 1
    }
    $ready = $(if ($d.Status -eq 0) { 'OK' } else { $d.Sense() })
    $r = $d.Send([byte[]](0x46, 2, 0, 0, 0, 0, 0, 0, 8, 0), 8, 30)
    $names = @{ 0 = 'none'; 8 = 'CD-ROM'; 9 = 'CD-R'; 0x10 = 'DVD-ROM' }
    $p = $(if ($r.Length -ge 8) { [int](Num $r 6 2) } else { 0 })
    $r = $d.Send([byte[]](0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0), 8, 30)
    $last = $(if ($d.Status -eq 0 -and $r.Length -ge 8) { Num $r 0 4 } else { 'error ' + $d.Sense() })
    Write-Host ('{0}: ready {1}, profile 0x{2:X4} {3}, last sector {4}' -f $title, $ready, $p, $names[$p], $last)
}

$target = [SacdLogDrive]::DosTarget($Drive)
if ($target -match 'CdRom(\d+)$') { $paths = @("\\.\CdRom$($Matches[1])", "\\.\$Drive") } else { $paths = @("\\.\$Drive") }
$d = $null
foreach ($p in $paths) {
    $e = [SacdLogDrive]::TryOpen($p, 3, [ref]$d)
    if ($d) { break }
    Write-Host "Cannot open ${p}: Windows error $e"
}
if (-not $d) { exit 1 }

try {
    $q = $d.Send([byte[]](0x12, 0, 0, 0, 0x60, 0), 0x60, 30)
    if ($q.Length -ge 36) { Write-Host ('Drive: ' + [Text.Encoding]::ASCII.GetString($q, 8, 28)) }
    Show-State 'Before'

    # READ DISC RAW, one sector at LBA 0. 0x20 is the layer switch flag, the lowest 2 bits are the
    # disc type (0 = CD, 1 = DVD)
    if ($Layer -eq 'SACD') { $flags = 0x21; $length = 2064 } else { $flags = 0x20; $length = 2352 }
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $r = $d.Send([byte[]](0xC0, $flags, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0), $length, 120)
    $seconds = $watch.Elapsed.TotalSeconds
    if ($d.Status -eq 0) {
        Write-Host ('Switch to {0}: OK, {1:F1} s, first bytes {2}' -f $Layer, $seconds, (Hex $r[0..15]))
    } else {
        Write-Host ('Switch to {0}: error {1}, {2:F1} s' -f $Layer, $d.Sense(), $seconds)
    }
    Show-State 'After'
} finally {
    $d.Dispose()
}
