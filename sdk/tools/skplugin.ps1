<#
.SYNOPSIS
  Signing keys, signed packages and version.ini entries for Special K plug-ins.

.DESCRIPTION
  Special K checks plug-in downloads with an ECDSA P-256 signature over the
  file's SHA-256, against the base64 key in plugin.json's "update": { "signing_key" }.
  Windows PowerShell 5.1 and later; packing needs 7-Zip (7z.exe).

    NewKey   Makes a key pair. Prints the public key for plugin.json and writes the
             private key (base64) to -KeyFile. Keep that file secret, with a backup:
             for GitHub Actions, store its content as a repository secret.

    Pack     Makes <name>.skplugin from a plug-in folder (plugin.json, DLLs, PDBs):
             a 7z with files.sha256 listing every file and files.sig signing it, so
             Special K can check a package dropped into a game folder. The same file
             serves as the update archive that version.ini points at.

    Sign     Prints the SHA256= and Signature= lines of version.ini's [Archive.*]
             section for a file (the .skplugin made by Pack).

  The private key comes from -KeyFile, or from the SKPLUGIN_SIGNING_KEY environment
  variable (a GitHub Actions secret). Without one, Pack makes an unsigned package
  and Sign prints only SHA256=.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File skplugin.ps1 NewKey -KeyFile FAR.key

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File skplugin.ps1 Pack -Folder build\Release -Out FAR.skplugin -KeyFile FAR.key

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File skplugin.ps1 Sign -File FAR.skplugin -KeyFile FAR.key
#>
param (
  [Parameter(Mandatory = $true, Position = 0)]
  [ValidateSet('NewKey', 'Pack', 'Sign')]
  [string] $Command,

  [string] $KeyFile,
  [string] $Folder,
  [string] $Out,
  [string] $File,
  [string[]] $Include = @('plugin.json', '*.dll', '*.pdb'),
  [string] $SevenZip
)

$ErrorActionPreference = 'Stop'

Add-Type -AssemblyName System.Core

function Get-PrivateKey
{
  $b64 = $null

  if ($KeyFile)                         { $b64 = (Get-Content -Raw $KeyFile).Trim() }
  elseif ($env:SKPLUGIN_SIGNING_KEY)    { $b64 = $env:SKPLUGIN_SIGNING_KEY.Trim() }

  if (-not $b64) { return $null }

  $blob = [Convert]::FromBase64String($b64)
  $key  = [Security.Cryptography.CngKey]::Import($blob, [Security.Cryptography.CngKeyBlobFormat]::EccPrivateBlob)

  return New-Object Security.Cryptography.ECDsaCng($key)
}

# The public key as Special K reads it: base64 of X and Y (BCRYPT_ECCKEY_BLOB without its header)
function Get-PublicKeyText ($ecdsa)
{
  $blob = $ecdsa.Key.Export([Security.Cryptography.CngKeyBlobFormat]::EccPublicBlob)
  return [Convert]::ToBase64String($blob, 8, 64)
}

function Get-Sha256 ([byte[]] $bytes)
{
  $sha = [Security.Cryptography.SHA256]::Create()
  try     { return $sha.ComputeHash($bytes) }
  finally { $sha.Dispose() }
}

function ConvertTo-Hex ([byte[]] $bytes)
{
  return (($bytes | ForEach-Object { $_.ToString('x2') }) -join '')
}

# r and s, 32 bytes each: what CNG's BCryptVerifySignature expects
function Get-Signature ($ecdsa, [byte[]] $hash)
{
  return [Convert]::ToBase64String($ecdsa.SignHash($hash))
}

function Find-SevenZip
{
  if ($SevenZip) { return $SevenZip }

  $onPath = Get-Command 7z.exe -ErrorAction SilentlyContinue
  if ($onPath) { return $onPath.Source }

  foreach ($dir in @($env:ProgramFiles, ${env:ProgramFiles(x86)})) {
    if ($dir -and (Test-Path "$dir\7-Zip\7z.exe")) { return "$dir\7-Zip\7z.exe" }
  }

  throw 'skplugin.ps1: 7z.exe not found (install 7-Zip, or pass -SevenZip)'
}

switch ($Command)
{
  'NewKey'
  {
    if (-not $KeyFile) { throw 'skplugin.ps1 NewKey: pass -KeyFile <where to write the private key>' }
    if (Test-Path $KeyFile) { throw "skplugin.ps1 NewKey: $KeyFile exists; not overwriting a key" }

    $params = New-Object Security.Cryptography.CngKeyCreationParameters
    $params.ExportPolicy = [Security.Cryptography.CngExportPolicies]::AllowPlaintextExport

    $key   = [Security.Cryptography.CngKey]::Create([Security.Cryptography.CngAlgorithm]::ECDsaP256, [NullString]::Value, $params)  # unnamed: not kept in the key store
    $ecdsa = New-Object Security.Cryptography.ECDsaCng($key)

    $private = [Convert]::ToBase64String($key.Export([Security.Cryptography.CngKeyBlobFormat]::EccPrivateBlob))
    [IO.File]::WriteAllText($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($KeyFile), $private)

    "Private key written to ${KeyFile}: keep it secret, and keep a backup."
    ''
    'Public key, for plugin.json("update": { "signing_key": ... }):'
    Get-PublicKeyText $ecdsa
  }

  'Pack'
  {
    if (-not $Folder -or -not $Out) { throw 'skplugin.ps1 Pack: pass -Folder and -Out' }

    $src = (Resolve-Path $Folder).Path
    if (-not (Test-Path (Join-Path $src 'plugin.json'))) { throw "skplugin.ps1 Pack: $src has no plugin.json" }

    $stage = Join-Path ([IO.Path]::GetTempPath()) ('skplugin_' + [Guid]::NewGuid().ToString('N'))
    $null  = New-Item -ItemType Directory $stage

    try {
      $files = foreach ($pattern in $Include) { Get-ChildItem -File (Join-Path $src $pattern) -ErrorAction SilentlyContinue }
      $files = $files | Sort-Object Name -Unique

      foreach ($f in $files) { Copy-Item $f.FullName $stage }

      # sha256sum format, sorted by name; signed as a whole
      $list = ($files | ForEach-Object {
        (ConvertTo-Hex (Get-Sha256 ([IO.File]::ReadAllBytes((Join-Path $stage $_.Name))))) + '  ' + $_.Name
      }) -join "`n"
      $list += "`n"

      $listBytes = [Text.Encoding]::UTF8.GetBytes($list)
      [IO.File]::WriteAllBytes((Join-Path $stage 'files.sha256'), $listBytes)

      $ecdsa = Get-PrivateKey

      if ($ecdsa) {
        [IO.File]::WriteAllText((Join-Path $stage 'files.sig'), (Get-Signature $ecdsa (Get-Sha256 $listBytes)))
        "Signed with key $(Get-PublicKeyText $ecdsa)"

        $manifest = Get-Content -Raw (Join-Path $stage 'plugin.json') | ConvertFrom-Json
        if ($manifest.update.signing_key -ne (Get-PublicKeyText $ecdsa)) {
          Write-Warning "plugin.json's signing_key is not this key: Special K will refuse the package"
        }
      }
      else {
        'Unsigned: no -KeyFile or SKPLUGIN_SIGNING_KEY'
      }

      $outPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out)
      if (Test-Path $outPath) { Remove-Item $outPath }

      $exe = Find-SevenZip
      Push-Location $stage
      try   { & $exe a -t7z -mx=9 -bd -bso0 $outPath '*' | Out-Null }
      finally { Pop-Location }

      if ($LASTEXITCODE -ne 0) { throw "7z failed ($LASTEXITCODE)" }

      "Packed $($files.Count) file(s) into $outPath"
    }
    finally {
      Remove-Item -Recurse -Force $stage
    }
  }

  'Sign'
  {
    if (-not $File) { throw 'skplugin.ps1 Sign: pass -File' }

    $hash  = Get-Sha256 ([IO.File]::ReadAllBytes((Resolve-Path $File).Path))
    $ecdsa = Get-PrivateKey

    "SHA256=$(ConvertTo-Hex $hash)"
    if ($ecdsa) { "Signature=$(Get-Signature $ecdsa $hash)" }
  }
}
