$ErrorActionPreference = 'Stop'
nuget install Microsoft.Windows.WDK.ARM64 -Version 10.0.26100.1 -OutputDirectory pk -Source https://api.nuget.org/v3/index.json
if ($LASTEXITCODE) { throw 'nuget failed' }
function Find1($file, $like) {
  $f = Get-ChildItem pk -Recurse -File -Filter $file | Where-Object { $_.FullName -like $like } | Select-Object -First 1
  if (-not $f) { Get-ChildItem pk -Recurse -File -Filter $file | ForEach-Object { Write-Host $_.FullName }; throw "not found: $file ($like)" }
  Write-Host "found $($f.FullName)"
  $f.DirectoryName
}
$km = Find1 ntddk.h '*\km\*'
$shared = Find1 ntdef.h '*\shared\*'
$wdf = Find1 wdf.h '*\kmdf\1.15\*'
$klib = Find1 ntoskrnl.lib '*\km\arm64\*'
$wlib = Find1 WdfLdr.lib '*\arm64\1.15\*'
$env:INCLUDE = "$km\crt;$km;$shared;$wdf;$env:INCLUDE"
New-Item -ItemType Directory out -Force | Out-Null
cl /nologo /c /kernel /W3 /GS /D_ARM64_ /D_WIN32_WINNT=0x0A00 /DNTDDI_VERSION=0x0A000008 /DKMDF_VERSION_MAJOR=1 /DKMDF_VERSION_MINOR=15 driver\RivaButtons.c /Foout\RivaButtons.obj
if ($LASTEXITCODE) { throw 'compile failed' }
# find which libraries really DEFINE the helper symbols (kernel libs first)
$need = '__security_push_cookie','__security_pop_cookie','_InterlockedCompareExchange','_InterlockedDecrement','_InterlockedExchange'
$cands = @(Get-ChildItem $klib -Filter *.lib) + @(Get-ChildItem "$env:VCToolsInstallDir\lib\arm64" -Filter *.lib)
$extra = @()
foreach ($c in $cands) {
  if (-not $need) { break }
  if ($c.Name -eq 'vhfkm.lib') { continue }
  $syms = (dumpbin /nologo /linkermember:1 $c.FullName) -join "`n"
  $hit = @($need | Where-Object { $syms -cmatch "(?m)\s$_\s*$" })
  if ($hit) { Write-Host "$($c.FullName) provides $hit"; $extra += $c.FullName; $need = @($need | Where-Object { $hit -notcontains $_ }) }
}
if ($need) { Write-Host "no library defines: $need" }
link /nologo /driver /subsystem:native /machine:arm64 /entry:FxDriverEntry /nodefaultlib /out:out\RivaButtons.sys out\RivaButtons.obj "/libpath:$klib" "/libpath:$wlib" ntoskrnl.lib hal.lib ntstrsafe.lib vhfkm.lib WdfLdr.lib WdfDriverEntry.lib BufferOverflowFastFailK.lib $extra
if ($LASTEXITCODE) { throw 'link failed' }
Copy-Item driver\RivaButtons.inf out\
$cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=Riva Test' -NotBefore (Get-Date '2020-01-01') -NotAfter (Get-Date '2035-01-01') -CertStoreLocation Cert:\CurrentUser\My
$sign = (Get-ChildItem pk, "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Recurse -Filter signtool.exe | Where-Object FullName -like '*x64*' | Select-Object -First 1).FullName
& $sign sign /fd SHA256 /sha1 $cert.Thumbprint out\RivaButtons.sys
if ($LASTEXITCODE) { throw 'sign failed' }
$inf2cat = (Get-ChildItem pk, "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Recurse -Filter Inf2Cat.exe | Select-Object -First 1).FullName
if (-not $inf2cat) { throw 'Inf2Cat not found' }
Remove-Item out\RivaButtons.obj
& $inf2cat /driver:out /os:10_RS3_ARM64 /uselocaltime
if ($LASTEXITCODE) { throw 'inf2cat failed' }
& $sign sign /fd SHA256 /sha1 $cert.Thumbprint out\RivaButtons.cat
if ($LASTEXITCODE) { throw 'cat sign failed' }
# trust.reg: imports the test certificate into the phone's offline SOFTWARE hive
Export-Certificate -Cert $cert -FilePath out\RivaButtons.cer | Out-Null
$reg = 'Windows Registry Editor Version 5.00', ''
foreach ($store in 'Root','TrustedPublisher') {
  certutil -f -addstore $store out\RivaButtons.cer
  if ($LASTEXITCODE) { throw "addstore $store failed" }
  reg export "HKLM\SOFTWARE\Microsoft\SystemCertificates\$store\Certificates\$($cert.Thumbprint)" tmp.reg /y
  if ($LASTEXITCODE) { throw "reg export $store failed" }
  $reg += Get-Content tmp.reg | Select-Object -Skip 1 | ForEach-Object { $_.Replace('HKEY_LOCAL_MACHINE\SOFTWARE\', 'HKEY_LOCAL_MACHINE\RIVASW\') }
}
$reg | Set-Content out\trust.reg -Encoding Unicode
Remove-Item tmp.reg
