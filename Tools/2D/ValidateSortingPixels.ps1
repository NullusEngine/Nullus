param(
 [Parameter(Mandatory=$true)][string]$Image,
 [Parameter(Mandatory=$true)][string]$Output
)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
$bitmap=[Drawing.Bitmap]::new((Resolve-Path -LiteralPath $Image).Path)
try{
 $probes=@()
 $scale=$bitmap.Height/3.6
 foreach($probe in @(
  @{Name='group behind external';X=-1.95;Color=@(0,255,0,255)},
  @{Name='group in front of external';X=-.65;Color=@(255,0,0,255)},
  @{Name='center sort point';X=.65;Color=@(0,255,0,255)},
  @{Name='pivot sort point';X=1.95;Color=@(255,0,0,255)}
 )){
  $px=[int][Math]::Round($bitmap.Width/2+$probe.X*$scale);$py=[int]($bitmap.Height/2);$passed=$true
  for($dy=-2;$dy -le 2;++$dy){for($dx=-2;$dx -le 2;++$dx){
   $pixel=$bitmap.GetPixel($px+$dx,$py+$dy)
   if($pixel.R -ne $probe.Color[0] -or $pixel.G -ne $probe.Color[1] -or $pixel.B -ne $probe.Color[2] -or $pixel.A -ne $probe.Color[3]){$passed=$false}
  }}
  $pixel=$bitmap.GetPixel($px,$py)
  $probes+=@{Name=$probe.Name;Pixel=@($px,$py);Expected=$probe.Color;Observed=@([int]$pixel.R,[int]$pixel.G,[int]$pixel.B,[int]$pixel.A);Passed=$passed}
 }
 $success=@($probes|Where-Object {-not $_.Passed}).Count -eq 0
 @{Passed=$success;Image=(Resolve-Path -LiteralPath $Image).Path;Dimensions=@($bitmap.Width,$bitmap.Height);Probes=$probes}|
  ConvertTo-Json -Depth 6|Set-Content -LiteralPath $Output -Encoding utf8NoBOM
 if(-not $success){throw 'The packaged sorting scene has incorrect overlap pixels.'}
 Write-Output 'All four packaged sorting probes passed (25 pixels each).'
}finally{$bitmap.Dispose()}
