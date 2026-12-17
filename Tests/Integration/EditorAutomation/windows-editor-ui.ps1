# Trusted acceptance helper only. Never exposed through MCP/Control Host.
param([Parameter(Mandatory=$true)][int]$ProcessId,
      [Parameter(Mandatory=$true)][string]$ExpectedImage,
      [ValidateSet('Inspect','Capture','Click','Escape','CaptureOwned','ClickOwned','EscapeOwned','Close','Discard','StallMain')][string]$Action='Inspect',
      [string]$Output='', [int]$X=0, [int]$Y=0,
      [ValidateRange(1,5000)][int]$DurationMs=3000)
$ErrorActionPreference='Stop'
$target=[Diagnostics.Process]::GetProcessById($ProcessId)
$startedAt=$target.StartTime.ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ss.fffZ')
if (-not [IO.Path]::GetFullPath($target.MainModule.FileName).Equals([IO.Path]::GetFullPath($ExpectedImage),[StringComparison]::OrdinalIgnoreCase)) { throw 'Unexpected test process image' }
Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class NullusEditorUiProbe {
 public delegate bool EnumProc(IntPtr hwnd, IntPtr data);
 [StructLayout(LayoutKind.Sequential)] public struct RECT {public int Left,Top,Right,Bottom;}
 [StructLayout(LayoutKind.Sequential)] public struct POINT {public int X,Y;}
 public class Window {public long Handle;public string Title,Class;public RECT Bounds;public uint Thread;public bool Visible;}
 [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc callback,IntPtr data);
 [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd,out uint pid);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr hwnd,StringBuilder text,int count);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr hwnd,StringBuilder text,int count);
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd,out RECT rect);
 [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hwnd,out RECT rect);
 [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr hwnd,ref POINT point);
 [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
 [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hwnd,int state);
 [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hwnd);
 [DllImport("user32.dll")] public static extern void SwitchToThisWindow(IntPtr hwnd,bool altTab);
 [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
 [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
 [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr hwnd);
 [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hwnd,IntPtr after,int x,int y,int width,int height,uint flags);
 [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint from,uint to,bool attach);
 [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
 [DllImport("user32.dll")] public static extern IntPtr SendMessageTimeout(IntPtr hwnd,uint message,IntPtr wparam,IntPtr lparam,uint flags,uint timeout,out IntPtr result);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd,uint message,IntPtr wparam,IntPtr lparam);
 [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hwnd,IntPtr dc,uint flags);
 [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd,int id);
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);
 [DllImport("user32.dll")] public static extern void mouse_event(uint flags,uint x,uint y,uint data,UIntPtr extra);
 [DllImport("user32.dll")] public static extern void keybd_event(byte key,byte scan,uint flags,UIntPtr extra);
 [DllImport("kernel32.dll")] public static extern IntPtr OpenThread(uint access,bool inherit,uint id);
 [DllImport("kernel32.dll")] public static extern uint SuspendThread(IntPtr thread);
 [DllImport("kernel32.dll")] public static extern uint ResumeThread(IntPtr thread);
 [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr handle);
 public static List<Window> Windows(int id) {
   var windows=new List<Window>();EnumWindows((hwnd,data)=>{uint owner;uint thread=GetWindowThreadProcessId(hwnd,out owner);if(owner==(uint)id){var title=new StringBuilder(1024);var cls=new StringBuilder(128);RECT bounds;GetWindowText(hwnd,title,title.Capacity);GetClassName(hwnd,cls,cls.Capacity);GetWindowRect(hwnd,out bounds);windows.Add(new Window{Handle=hwnd.ToInt64(),Title=title.ToString(),Class=cls.ToString(),Bounds=bounds,Thread=thread,Visible=IsWindowVisible(hwnd)});}return true;},IntPtr.Zero);return windows;
 }
 public static void Foreground(IntPtr hwnd) {
   ShowWindow(hwnd,9);uint ignored;uint foreground=GetWindowThreadProcessId(GetForegroundWindow(),out ignored);uint caller=GetCurrentThreadId();bool attached=foreground!=0&&foreground!=caller&&AttachThreadInput(caller,foreground,true);
   try{BringWindowToTop(hwnd);SetForegroundWindow(hwnd);}finally{if(attached)AttachThreadInput(caller,foreground,false);}
   SetWindowPos(hwnd,new IntPtr(-1),0,0,0,0,0x43);SetWindowPos(hwnd,new IntPtr(-2),0,0,0,0,0x43);SwitchToThisWindow(hwnd,true);SetForegroundWindow(hwnd);
 }
}
'@
[void][NullusEditorUiProbe]::SetThreadDpiAwarenessContext([IntPtr](-4))
$windows=@([NullusEditorUiProbe]::Windows($ProcessId))
$main=$windows | Where-Object {$_.Visible -and $_.Class -like 'GLFW*' -and ($_.Bounds.Right-$_.Bounds.Left) -gt 200 -and ($_.Bounds.Bottom-$_.Bounds.Top) -gt 200} | Sort-Object @{Expression={($_.Bounds.Right-$_.Bounds.Left)*($_.Bounds.Bottom-$_.Bounds.Top)};Descending=$true} | Select-Object -First 1
if (-not $main) { throw 'No real Editor main window is available' }
$handle=[IntPtr]$main.Handle
$result=[IntPtr]::Zero
$responsive=[NullusEditorUiProbe]::SendMessageTimeout($handle,0,[IntPtr]::Zero,[IntPtr]::Zero,2,1000,[ref]$result) -ne [IntPtr]::Zero
$captureEvidence=$null
if ($Action -eq 'StallMain') {
 $thread=[NullusEditorUiProbe]::OpenThread(2,$false,$main.Thread)
 if ($thread -eq [IntPtr]::Zero) { throw 'Cannot open owned Editor main thread' }
 $suspended=$false
 try {
   if ([NullusEditorUiProbe]::SuspendThread($thread) -eq [uint32]::MaxValue) { throw 'Cannot suspend Editor main thread' }
   $suspended=$true
   [Threading.Thread]::Sleep($DurationMs)
 } finally {if ($suspended) {[void][NullusEditorUiProbe]::ResumeThread($thread)};[void][NullusEditorUiProbe]::CloseHandle($thread)}
} elseif ($Action -eq 'Close') {
 if (-not [NullusEditorUiProbe]::PostMessage($handle,0x10,[IntPtr]::Zero,[IntPtr]::Zero)) {throw 'Cannot request normal Editor close'}
} elseif ($Action -eq 'Discard') {
 $dialog=$windows | Where-Object {$_.Class -eq '#32770' -and $_.Visible} | Select-Object -First 1
 if (-not $dialog) {throw 'No owned save confirmation dialog exists'}
 $button=[NullusEditorUiProbe]::GetDlgItem([IntPtr]$dialog.Handle,7)
 if ($button -eq [IntPtr]::Zero) {throw 'No explicit No/Discard button exists'}
 [void][NullusEditorUiProbe]::PostMessage($button,0xF5,[IntPtr]::Zero,[IntPtr]::Zero)
} elseif ($Action -in @('CaptureOwned','ClickOwned','EscapeOwned')) {
 $client=[NullusEditorUiProbe+RECT]::new();[void][NullusEditorUiProbe]::GetClientRect($handle,[ref]$client)
 if($Action -eq 'ClickOwned') {
   if($X -lt 0 -or $Y -lt 0 -or $X -ge $client.Right -or $Y -ge $client.Bottom){throw 'Click outside owned Editor client area'}
   [void][NullusEditorUiProbe]::PostMessage($handle,0x6,[IntPtr]1,[IntPtr]::Zero)
   [void][NullusEditorUiProbe]::PostMessage($handle,0x7,[IntPtr]::Zero,[IntPtr]::Zero)
   $origin=[NullusEditorUiProbe+POINT]::new();[void][NullusEditorUiProbe]::ClientToScreen($handle,[ref]$origin)
   # Position the pointer for the Editor's existing poll path; button messages
   # still go only to this pinned HWND, never to another foreground process.
   [void][NullusEditorUiProbe]::SetCursorPos($origin.X+$X,$origin.Y+$Y)
   [Threading.Thread]::Sleep(80)
   $position=[IntPtr](($Y -shl 16) -bor ($X -band 65535))
   [void][NullusEditorUiProbe]::PostMessage($handle,0x200,[IntPtr]::Zero,$position)
   [void][NullusEditorUiProbe]::PostMessage($handle,0x201,[IntPtr]1,$position)
   [Threading.Thread]::Sleep(150)
   [void][NullusEditorUiProbe]::PostMessage($handle,0x202,[IntPtr]::Zero,$position)
 } elseif($Action -eq 'EscapeOwned') {
   [void][NullusEditorUiProbe]::PostMessage($handle,0x100,[IntPtr]27,[IntPtr]0x10001)
   [Threading.Thread]::Sleep(150)
   [void][NullusEditorUiProbe]::PostMessage($handle,0x101,[IntPtr]27,[IntPtr]3221291009)
 } else {
   $outputPath=[IO.Path]::GetFullPath($Output)
   $validationRoot=[IO.Path]::GetFullPath([IO.Path]::Combine($PSScriptRoot,'..','..','tmp'))+[IO.Path]::DirectorySeparatorChar
   if(-not $outputPath.StartsWith($validationRoot,[StringComparison]::OrdinalIgnoreCase) -or [IO.Path]::GetExtension($outputPath) -ne '.png'){throw 'Screenshot must stay inside task validation workspace'}
   [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($outputPath));Add-Type -AssemblyName System.Drawing
   $image=[Drawing.Bitmap]::new($client.Right,$client.Bottom);$graphics=[Drawing.Graphics]::FromImage($image);$dc=$graphics.GetHdc()
   try{if(-not [NullusEditorUiProbe]::PrintWindow($handle,$dc,3)){throw 'Owned window capture failed'}}finally{$graphics.ReleaseHdc($dc);$graphics.Dispose()}
   try{
     # Compare the File menu region, excluding animated scene pixels and the
     # FPS/task footer. Whole-image changes cannot prove a menu interaction.
     if($image.Width -lt 320 -or $image.Height -lt 170){throw 'Owned client is too small for the menu acceptance region'}
     $region=[Drawing.Rectangle]::new(8,36,290,120)
     $crop=$image.Clone($region,[Drawing.Imaging.PixelFormat]::Format32bppArgb)
     $stream=[IO.MemoryStream]::new();$sha=[Security.Cryptography.SHA256]::Create()
     try{
       $crop.Save($stream,[Drawing.Imaging.ImageFormat]::Bmp)
       $digest=[BitConverter]::ToString($sha.ComputeHash($stream.ToArray())).Replace('-','').ToLowerInvariant()
       $captureEvidence=@{clientWidth=$image.Width;clientHeight=$image.Height;menuRegionHash=$digest;menuRegion=@{x=8;y=36;width=290;height=120}}
     }finally{$sha.Dispose();$stream.Dispose();$crop.Dispose()}
     $image.Save($outputPath,[Drawing.Imaging.ImageFormat]::Png)
   }finally{$image.Dispose()}
 }
} elseif ($Action -in @('Capture','Click','Escape')) {
 $foregroundOwner=[uint32]0
 for($attempt=0;$attempt -lt 8;$attempt++) {
   [NullusEditorUiProbe]::Foreground($handle)
   [Threading.Thread]::Sleep(200)
   [void][NullusEditorUiProbe]::GetWindowThreadProcessId([NullusEditorUiProbe]::GetForegroundWindow(),[ref]$foregroundOwner)
   if($foregroundOwner -eq $ProcessId) {break}
 }
 if ($foregroundOwner -ne $ProcessId) {throw ('Refusing to capture or click another foreground application (owned='+$ProcessId+', foreground='+$foregroundOwner+')')}
 $client=[NullusEditorUiProbe+RECT]::new();[void][NullusEditorUiProbe]::GetClientRect($handle,[ref]$client)
 $origin=[NullusEditorUiProbe+POINT]::new();[void][NullusEditorUiProbe]::ClientToScreen($handle,[ref]$origin)
 if ($Action -eq 'Click') {
   if ($X -lt 0 -or $Y -lt 0 -or $X -ge $client.Right -or $Y -ge $client.Bottom) {throw 'Click outside owned Editor client area'}
   [void][NullusEditorUiProbe]::SetCursorPos($origin.X+$X,$origin.Y+$Y)
   [NullusEditorUiProbe]::mouse_event(2,0,0,0,[UIntPtr]::Zero);[NullusEditorUiProbe]::mouse_event(4,0,0,0,[UIntPtr]::Zero)
 } elseif ($Action -eq 'Escape') {
   [NullusEditorUiProbe]::keybd_event(27,0,0,[UIntPtr]::Zero);[NullusEditorUiProbe]::keybd_event(27,0,2,[UIntPtr]::Zero)
 } else {
   $outputPath=[IO.Path]::GetFullPath($Output)
   $validationRoot=[IO.Path]::GetFullPath([IO.Path]::Combine($PSScriptRoot,'..','..','tmp'))+[IO.Path]::DirectorySeparatorChar
   if (-not $outputPath.StartsWith($validationRoot,[StringComparison]::OrdinalIgnoreCase) -or [IO.Path]::GetExtension($outputPath) -ne '.png') {throw 'Screenshot must be a PNG inside the task validation workspace'}
   [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($outputPath))
   Add-Type -AssemblyName System.Drawing
   $image=[Drawing.Bitmap]::new($client.Right,$client.Bottom)
   $graphics=[Drawing.Graphics]::FromImage($image)
   try {$graphics.CopyFromScreen($origin.X,$origin.Y,0,0,$image.Size);$image.Save($outputPath,[Drawing.Imaging.ImageFormat]::Png)} finally {$graphics.Dispose();$image.Dispose()}
 }
}
$sample=@{processId=$ProcessId;action=$Action;responsive=$responsive;window=$main;windows=$windows;processStartedAt=$startedAt;observedAt=[DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ss.fffZ')}
if($null -ne $captureEvidence){$sample.capture=$captureEvidence}
if ($Action -eq 'Inspect') {$target.Refresh();$sample.cpuSeconds=$target.TotalProcessorTime.TotalSeconds;$sample.privateBytes=$target.PrivateMemorySize64}
$sample | ConvertTo-Json -Depth 5 -Compress
