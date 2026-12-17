param(
 [Parameter(Mandatory=$true)][string]$EditorExecutable,
 [Parameter(Mandatory=$true)][string]$ProjectFile,
 [Parameter(Mandatory=$true)][string]$EvidenceDirectory
)
$ErrorActionPreference='Stop'
$editor=(Resolve-Path -LiteralPath $EditorExecutable).Path
$project=(Resolve-Path -LiteralPath $ProjectFile).Path
$root=Split-Path -Parent $project
if([IO.Path]::GetExtension($project) -ne '.nullus' -or -not(Test-Path -LiteralPath (Join-Path $root 'Assets/Scenes/SortingValidation.scene'))){throw 'Use an existing project containing the sorting fixture.'}
$running=Get-CimInstance Win32_Process -Filter "Name='Editor.exe'"|Where-Object {$_.CommandLine -and $_.CommandLine.Contains($project)}
if($running){throw 'The selected project already has an Editor.'}
$evidence=[IO.Path]::GetFullPath($EvidenceDirectory)
if(Test-Path -LiteralPath $evidence){throw 'Choose a new evidence directory.'}
[void][IO.Directory]::CreateDirectory($evidence)
$originalProject=[IO.File]::ReadAllBytes($project)
[IO.File]::WriteAllBytes((Join-Path $evidence 'original-project.ini'),$originalProject)
Copy-Item -LiteralPath (Join-Path $root 'Assets/Scenes/SortingValidation.scene') -Destination (Join-Path $evidence 'original-sorting-scene.json')
$originalScene=Join-Path $root 'Assets/New Scene.scene'
$sceneHash=(Get-FileHash -LiteralPath $originalScene -Algorithm SHA256).Hash
$output=Join-Path $evidence 'workflow.json'
$old=[Environment]::GetEnvironmentVariable('NLS_SPRITE_SORTING_VALIDATION_OUTPUT','Process')
$owned=$null;$normalExit=$false;$result=$null;$workflowError=''
try{
 [Environment]::SetEnvironmentVariable('NLS_SPRITE_SORTING_VALIDATION_OUTPUT',$output,'Process')
 $owned=Start-Process -FilePath $editor -WorkingDirectory (Split-Path -Parent $editor) -WindowStyle Hidden -PassThru `
  -ArgumentList @(('"'+$project+'"'),'--backend','dx12','--no-renderdoc') `
  -RedirectStandardOutput (Join-Path $evidence 'editor.log') -RedirectStandardError (Join-Path $evidence 'editor-error.log')
 $handle=$owned.Handle
 @{ProcessId=$owned.Id;Project=$project;Editor=$editor;StartedUtc=[DateTime]::UtcNow.ToString('o')}|ConvertTo-Json|
  Set-Content -LiteralPath (Join-Path $evidence 'launch.json') -Encoding utf8NoBOM
 $deadline=[DateTime]::UtcNow.AddMinutes(10)
 while(-not(Test-Path -LiteralPath $output) -and -not $owned.WaitForExit(500)){
  if([DateTime]::UtcNow -gt $deadline){throw 'Sorting Editor workflow timed out.'}
 }
 if(Test-Path -LiteralPath $output){$result=Get-Content -LiteralPath $output -Raw|ConvertFrom-Json}
 if(-not $result -or -not $result.success){$workflowError="Sorting workflow failed: $($result.error)"}
}catch{$workflowError=$_.Exception.Message}finally{
 [Environment]::SetEnvironmentVariable('NLS_SPRITE_SORTING_VALIDATION_OUTPUT',$old,'Process')
 if($owned){
  if(-not $owned.HasExited){
   $closeRequested=$owned.CloseMainWindow()
   @{ProcessId=$owned.Id;CloseRequested=$closeRequested}|ConvertTo-Json|Set-Content -LiteralPath (Join-Path $evidence 'close.json') -Encoding utf8NoBOM
   $deadline=[DateTime]::UtcNow.AddSeconds(180)
   do{$normalExit=$owned.WaitForExit(500)}while(-not $normalExit -and [DateTime]::UtcNow -lt $deadline)
  }else{$normalExit=$true}
  if($normalExit){$owned.Refresh();@{ProcessId=$owned.Id;ExitCode=$owned.ExitCode}|ConvertTo-Json|Set-Content -LiteralPath (Join-Path $evidence 'exit.json') -Encoding utf8NoBOM}
  else{Write-Warning "Owned Editor PID $($owned.Id) is still running; it was not terminated."}
 }
}
if(-not $normalExit -or $owned.ExitCode -ne 0){throw 'The owned Editor did not exit normally.'}
function ReadUniqueIni([string]$text){
 $values=@{}
 foreach($line in ($text -split '\r?\n')){
  if([string]::IsNullOrWhiteSpace($line)){continue}
  $parts=$line.Split('=',2)
  if($parts.Count -ne 2 -or $values.ContainsKey($parts[0])){throw 'Expected unique flat project settings.'}
  $values.Add($parts[0],$parts[1])
 }
 return $values
}
$before=ReadUniqueIni([Text.Encoding]::UTF8.GetString($originalProject))
$after=ReadUniqueIni([IO.File]::ReadAllText($project))
$equal=$before.Count -eq $after.Count
foreach($key in $before.Keys){if(-not $after.ContainsKey($key) -or $before[$key] -cne $after[$key]){$equal=$false}}
# A failed owned workflow can close on its known validation scene. Restore only
# that specific setting after proving every other unique setting is identical.
$ownedSceneSetting=$false
if(-not $equal -and $workflowError -and $before.Count -eq $after.Count -and $after['last_opened_scene'] -eq 'Scenes/SortingValidation.scene'){
 $ownedSceneSetting=$true
 foreach($key in $before.Keys){if($key -ne 'last_opened_scene' -and (-not $after.ContainsKey($key) -or $before[$key] -cne $after[$key])){$ownedSceneSetting=$false}}
}
if($equal -or $ownedSceneSetting){
 Copy-Item -LiteralPath $project -Destination (Join-Path $evidence 'editor-saved-project.ini')
 [IO.File]::WriteAllBytes($project,$originalProject)
}
$preserved=$sceneHash -eq (Get-FileHash -LiteralPath $originalScene -Algorithm SHA256).Hash
$settingsRestored=$equal -or $ownedSceneSetting
@{success=($result.success -and $settingsRestored -and $preserved);workflow=$result;error=$workflowError;projectSettingsEqual=$equal;projectSettingsRestored=$settingsRestored;ownedLastSceneSettingRestored=$ownedSceneSetting;originalSceneUnchanged=$preserved;desktopInputInjected=$false}|
 ConvertTo-Json -Depth 10|Set-Content -LiteralPath (Join-Path $evidence 'evidence.json') -Encoding utf8NoBOM
if(-not $settingsRestored -or -not $preserved){throw 'Original project/scene preservation failed; diagnostic files were retained.'}
if($workflowError){throw $workflowError}
