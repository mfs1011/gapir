# gapir installer for Windows (x64; ARM64 Windows runs it through x64 emulation).
# Needs the GitHub CLI logged in to an account with access to the (private) repo:
#
#   gh api -H "Accept: application/vnd.github.raw" repos/mfs1011/gapir/contents/install.ps1 | Out-String | iex
#
# Large model too (1.1 GB):  $env:GAPIR_LARGE=1; <same command>
# Remove gapir:              $env:GAPIR_UNINSTALL=1; <same command>
# Env: GAPIR_VERSION=v0.2.0 (default: latest release), GAPIR_PREFIX, GAPIR_REPO
#
# Keep this file ASCII-only: Windows PowerShell 5 decodes piped text with the OEM code page.
& {
    $Repo = if ($env:GAPIR_REPO) { $env:GAPIR_REPO } else { 'mfs1011/gapir' }
    $ModelsTag = 'models-v1'
    $Prefix = if ($env:GAPIR_PREFIX) { $env:GAPIR_PREFIX } else { Join-Path $env:LOCALAPPDATA 'Programs\gapir' }
    $BinDir = Join-Path $Prefix 'bin'
    $State = Join-Path $env:LOCALAPPDATA 'gapir'

    function Fail([string]$msg) { Write-Host "gapir: $msg" -ForegroundColor Red; throw "gapir: $msg" }

    function Stop-Daemon {
        $exe = Join-Path $BinDir 'gapir.exe'
        if (Test-Path $exe) { & $exe --stop | Out-Null }
    }

    function Set-UserPath([bool]$add) {
        $cur = [Environment]::GetEnvironmentVariable('Path', 'User')
        $parts = @(if ($cur) { $cur -split ';' | Where-Object { $_ -and ($_ -ne $BinDir) } })
        if ($add) { $parts = @($BinDir) + $parts }
        [Environment]::SetEnvironmentVariable('Path', ($parts -join ';'), 'User')
        if ($add -and (($env:Path -split ';') -notcontains $BinDir)) { $env:Path = "$BinDir;$env:Path" }
    }

    function Test-Sum([string]$file, [string]$sums) {
        $name = Split-Path $file -Leaf
        $want = $null
        foreach ($line in Get-Content $sums) {
            $p = $line -split '\s+'
            if ($p.Count -ge 2 -and $p[1].TrimStart('*') -eq $name) { $want = $p[0].ToLower() }
        }
        if (-not $want) { Fail "$name uchun hash topilmadi" }
        $have = (Get-FileHash $file -Algorithm SHA256).Hash.ToLower()
        if ($have -ne $want) { Fail "$name buzilib yuklandi (sha256 mos emas), qaytadan urinib ko'ring" }
    }

    if ($env:GAPIR_UNINSTALL -eq '1') {
        Stop-Daemon
        Remove-Item -Recurse -Force $Prefix, $State -ErrorAction SilentlyContinue
        Set-UserPath $false
        Write-Host "gapir o'chirildi"
        return
    }

    if (-not [Environment]::Is64BitOperatingSystem) { Fail '64-bit Windows kerak' }
    if (-not (Get-Command gh -ErrorAction SilentlyContinue)) {
        Fail 'GitHub CLI (gh) kerak. O''rnatish: winget install --id GitHub.cli   keyin: gh auth login'
    }
    gh auth status 2>$null | Out-Null
    if ($LASTEXITCODE -ne 0) { Fail 'avval GitHub''ga kiring: gh auth login' }

    $tmp = Join-Path ([IO.Path]::GetTempPath()) ('gapir-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $tmp | Out-Null
    try {
        Write-Host '==> gapir (windows-x64) yuklanmoqda...'
        $tagArgs = @()
        if ($env:GAPIR_VERSION) { $tagArgs = @($env:GAPIR_VERSION) }
        gh release download @tagArgs --repo $Repo --pattern 'gapir-*-windows-x64.zip' --pattern 'SHA256SUMS' --dir $tmp
        if ($LASTEXITCODE -ne 0) { Fail "yuklab bo'lmadi. $Repo repoga kirish huquqingiz bormi?" }
        $zip = Get-ChildItem $tmp -Filter 'gapir-*-windows-x64.zip' | Select-Object -First 1
        Test-Sum $zip.FullName (Join-Path $tmp 'SHA256SUMS')
        tar.exe -xf $zip.FullName -C $tmp
        if ($LASTEXITCODE -ne 0) { Fail 'arxivni ochib bo''lmadi' }
        $src = Join-Path (Get-ChildItem $tmp -Directory -Filter 'gapir-*-windows-x64' | Select-Object -First 1).FullName 'gapir'

        Write-Host "==> $Prefix ga o'rnatilmoqda"
        Stop-Daemon
        $new = "$Prefix.new"; $old = "$Prefix.old"
        Remove-Item -Recurse -Force $new, $old -ErrorAction SilentlyContinue
        New-Item -ItemType Directory -Force -Path (Split-Path $Prefix) | Out-Null
        Copy-Item -Recurse $src $new
        $large = Join-Path $Prefix 'models\large'
        if (Test-Path $large) { Move-Item $large (Join-Path $new 'models\large') }
        if (Test-Path $Prefix) { Move-Item $Prefix $old }
        Move-Item $new $Prefix
        Remove-Item -Recurse -Force $old -ErrorAction SilentlyContinue

        if ($env:GAPIR_LARGE -eq '1' -and -not (Test-Path $large)) {
            Write-Host '==> large model yuklanmoqda (1.1 GB)...'
            $m = Join-Path $tmp 'm'
            gh release download $ModelsTag --repo $Repo --pattern 'gapir-model-large.tar.gz' --pattern 'SHA256SUMS' --dir $m
            if ($LASTEXITCODE -ne 0) { Fail "large modelni yuklab bo'lmadi" }
            Test-Sum (Join-Path $m 'gapir-model-large.tar.gz') (Join-Path $m 'SHA256SUMS')
            tar.exe -xzf (Join-Path $m 'gapir-model-large.tar.gz') -C $Prefix
            if ($LASTEXITCODE -ne 0) { Fail 'large modelni ochib bo''lmadi' }
        }

        Get-ChildItem $Prefix -Recurse -File | Unblock-File -ErrorAction SilentlyContinue
        Set-UserPath $true
    }
    finally {
        Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
    }

    $ver = & (Join-Path $BinDir 'gapir.exe') --version
    Write-Host "==> $ver o'rnatildi" -ForegroundColor Green
    if (Test-Path (Join-Path $Prefix 'models\large')) { Write-Host '    modellar: edge, large' }
    else { Write-Host '    modellar: edge  (large uchun: $env:GAPIR_LARGE=1 bilan qayta ishga tushiring)' }
    Write-Host 'Sinab ko''ring:  gapir "Assalomu alaykum"'
    Write-Host '(Boshqa ochiq terminallarda gapir ishlashi uchun ularni qayta oching.)'
}
