param([Parameter(Mandatory=$true)][ValidateSet('Protect','Check')][string]$Mode,
      [Parameter(Mandatory=$true)][string]$Path,
      [switch]$Contents)
$ErrorActionPreference = 'Stop'
$paths = @([IO.Path]::GetFullPath($Path))
if ($Contents) {
    if (-not [IO.Directory]::Exists($paths[0])) { throw 'Expected state directory' }
    $paths += [IO.Directory]::GetFileSystemEntries($paths[0])
}
$sid = [Security.Principal.WindowsIdentity]::GetCurrent().User
$system = [Security.Principal.SecurityIdentifier]::new('S-1-5-18')
foreach ($entry in $paths) {
$fullPath = $entry
$isDirectory = [IO.Directory]::Exists($fullPath)
if ($Contents -and $fullPath -ne $paths[0] -and $isDirectory) { throw 'Nested state directories are forbidden' }
if (([IO.File]::GetAttributes($fullPath) -band [IO.FileAttributes]::ReparsePoint) -ne 0) { throw 'Reparse points are forbidden' }
if ($Mode -eq 'Protect') {
    if ($isDirectory) { $acl = [Security.AccessControl.DirectorySecurity]::new() }
    else { $acl = [Security.AccessControl.FileSecurity]::new() }
    $acl.SetOwner($sid)
    $acl.SetAccessRuleProtection($true, $false)
    foreach ($identity in @($sid, $system)) {
        if ($isDirectory) {
            $rule = [Security.AccessControl.FileSystemAccessRule]::new($identity, 'FullControl', 'ContainerInherit,ObjectInherit', 'None', 'Allow')
        } else { $rule = [Security.AccessControl.FileSystemAccessRule]::new($identity, 'FullControl', 'Allow') }
        $acl.AddAccessRule($rule)
    }
    if ($isDirectory) { [IO.Directory]::SetAccessControl($fullPath,$acl) }
    else { [IO.File]::SetAccessControl($fullPath,$acl) }
}
if ($isDirectory) { $acl = [IO.Directory]::GetAccessControl($fullPath) }
else { $acl = [IO.File]::GetAccessControl($fullPath) }
if ($acl.GetOwner([Security.Principal.SecurityIdentifier]).Value -ne $sid.Value) { throw 'Unexpected state owner' }
if ($isDirectory -and -not $acl.AreAccessRulesProtected) { throw 'State directory permissions must be protected' }
$hasOwner = $false
foreach ($rule in $acl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier])) {
    if ($rule.AccessControlType -ne 'Allow' -or $rule.IdentityReference.Value -notin @($sid.Value,$system.Value)) { throw 'Unexpected ACL entry' }
    if ($rule.IdentityReference.Value -eq $sid.Value -and ($rule.FileSystemRights -band [Security.AccessControl.FileSystemRights]::FullControl) -eq [Security.AccessControl.FileSystemRights]::FullControl) { $hasOwner = $true }
}
if (-not $hasOwner) { throw 'State owner access missing' }
}
[Console]::Out.Write('OK')
