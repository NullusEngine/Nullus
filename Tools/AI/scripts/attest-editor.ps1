param([Parameter(Mandatory=$true)][ValidateRange(1,65535)][int]$ClientPort,
      [Parameter(Mandatory=$true)][ValidateRange(1,65535)][int]$HostPort,
      [Parameter(Mandatory=$true)][ValidateRange(1,2147483647)][int]$ExpectedPid)
$ErrorActionPreference = 'Stop'
try {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class NullusAiTcpOwner {
  [DllImport("iphlpapi.dll", SetLastError=true)]
  static extern uint GetExtendedTcpTable(IntPtr table, ref int size, bool order, int family, int cls, uint reserved);
  public static bool Owns(int client, int host, int pid) {
    int size=0; GetExtendedTcpTable(IntPtr.Zero,ref size,false,2,5,0);
    IntPtr memory=Marshal.AllocHGlobal(size);
    try {
      if(GetExtendedTcpTable(memory,ref size,false,2,5,0)!=0) return false;
      int count=Marshal.ReadInt32(memory);
      for(int i=0;i<count;i++) {
        IntPtr row=IntPtr.Add(memory,4+i*24);
        int lp=Marshal.ReadByte(row,8)*256+Marshal.ReadByte(row,9);
        int rp=Marshal.ReadByte(row,16)*256+Marshal.ReadByte(row,17);
        if(lp==client && rp==host && Marshal.ReadInt32(row,20)==pid && Marshal.ReadInt32(row,0)==5
           && Marshal.ReadByte(row,4)==127 && Marshal.ReadByte(row,5)==0 && Marshal.ReadByte(row,6)==0 && Marshal.ReadByte(row,7)==1
           && Marshal.ReadByte(row,12)==127 && Marshal.ReadByte(row,13)==0 && Marshal.ReadByte(row,14)==0 && Marshal.ReadByte(row,15)==1) return true;
      }
      return false;
    } finally { Marshal.FreeHGlobal(memory); }
  }
}
'@
    if (-not [NullusAiTcpOwner]::Owns($ClientPort,$HostPort,$ExpectedPid)) { throw 'Owner mismatch' }
    $peer = [System.Diagnostics.Process]::GetProcessById($ExpectedPid)
    $started = $peer.StartTime.ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ss.fffZ')
    $stream = [System.IO.File]::OpenRead($peer.MainModule.FileName)
    try { $sha = [System.Security.Cryptography.SHA256]::Create(); try { $hash = [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','').ToLowerInvariant() } finally { $sha.Dispose() } } finally { $stream.Dispose() }
    if (-not [NullusAiTcpOwner]::Owns($ClientPort,$HostPort,$ExpectedPid)) { throw 'Peer exited' }
    $currentPeer = [System.Diagnostics.Process]::GetProcessById($ExpectedPid)
    if ($currentPeer.StartTime.ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ss.fffZ') -ne $started) { throw 'Process identity changed' }
    @{processId=$ExpectedPid;processStartedAt=$started;imageHash=('sha256:'+$hash)} | ConvertTo-Json -Compress
} catch { [Console]::Error.WriteLine('Editor peer attestation failed'); exit 1 }
