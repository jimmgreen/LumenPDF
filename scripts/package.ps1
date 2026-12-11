# 生成便携目录 dist/LumenPDF-<版本>-win-x64、便携 zip，以及自写的安装程序 dist/LumenPDF-<版本>-setup.exe。
# 版本默认取自 CMakeLists.txt。用法：scripts/package.ps1 [-Version x.y.z] [-NoInstaller]
param([string]$Version='',[switch]$NoInstaller)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent
if(!$Version){$Version=(Select-String -LiteralPath "$root/CMakeLists.txt" -Pattern 'project\(LumenPDF VERSION ([0-9.]+)').Matches[0].Groups[1].Value}
$package=Join-Path $root "dist/LumenPDF-$Version-win-x64"
if(Test-Path -LiteralPath $package){Remove-Item -LiteralPath $package -Recurse -Force}
New-Item -ItemType Directory -Force -Path $package | Out-Null
Copy-Item -LiteralPath "$root/build/app/LumenPDF.exe" -Destination $package
Copy-Item -LiteralPath "$root/README.md","$root/LICENSE" -Destination $package
$vswhere=Join-Path ([Environment]::GetEnvironmentVariable('ProgramFiles(x86)')) 'Microsoft Visual Studio/Installer/vswhere.exe'
$vs=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$vs){throw 'Visual Studio runtime source not found'}
$crt=Get-ChildItem -LiteralPath "$vs/VC/Redist/MSVC" -Directory | Where-Object Name -Match '^14\.' | Sort-Object Name -Descending | Select-Object -First 1
$crtDir=Get-ChildItem -Path "$($crt.FullName)/x64/Microsoft.VC*.CRT" -Directory | Select-Object -First 1
if(!$crtDir){throw 'C++ x64 redistributable runtime not found'}
Get-ChildItem -LiteralPath $crtDir.FullName -Filter '*.dll' | Copy-Item -Destination $package
$notices=Join-Path $package 'notices'
New-Item -ItemType Directory -Force -Path $notices | Out-Null
# 界面库 LiquidGlassUI：第三方声明（光学算法、Paper Shaders、Hugeicons）；其底层部分代码迁自 LUMENUI（MIT），找得到就一并附上。
$lg=if(Test-Path -LiteralPath "$root/third_party/LiquidGlassUI/CMakeLists.txt"){"$root/third_party/LiquidGlassUI"}else{"$root/../LiquidGlassUI"}
if(Test-Path -LiteralPath "$lg/THIRD_PARTY_NOTICES.md"){Copy-Item -LiteralPath "$lg/THIRD_PARTY_NOTICES.md" -Destination "$notices/LiquidGlassUI-notices.md"}else{Write-Warning "找不到 LiquidGlassUI/THIRD_PARTY_NOTICES.md，便携包未包含界面库声明"}
$lumenLicense=@("$lg/third_party/LUMENUI-LICENSE.txt","$root/third_party/LUMENUI/LICENSE","$root/../LUMENUI/LICENSE") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if($lumenLicense){Copy-Item -LiteralPath $lumenLicense -Destination "$notices/LUMEN-MIT.txt"}
$paper=Join-Path $lg 'third_party/paper-shaders'
if(Test-Path -LiteralPath "$paper/LICENSE"){New-Item -ItemType Directory -Force -Path "$notices/PaperShaders" | Out-Null;Copy-Item -LiteralPath "$paper/LICENSE","$paper/NOTICE" -Destination "$notices/PaperShaders" -ErrorAction SilentlyContinue}
$mu=Join-Path $root 'build/deps/mupdf-1.28.4-source'
$licenseFiles=Get-ChildItem -LiteralPath $mu -Recurse -File | Where-Object { $_.Name -match '^(LICENSE|COPYING|NOTICE|OFL|copyright)([._-]|$)' }
foreach($file in $licenseFiles){
    $relative=$file.FullName.Substring($mu.Length).TrimStart('\','/')
    $target=Join-Path "$notices/MuPDF" $relative
    New-Item -ItemType Directory -Force -Path (Split-Path $target -Parent) | Out-Null
    Copy-Item -LiteralPath $file.FullName -Destination $target
}
$files=Get-ChildItem -LiteralPath $package -Recurse -File
$bytes=($files | Measure-Object Length -Sum).Sum
$report=[ordered]@{version=$Version;platform='Windows x64';files=$files.Count;bytes=$bytes;MiB=[math]::Round($bytes/1MB,2);externalOptional=@('Microsoft Word','LibreOffice');exeSha256=(Get-FileHash "$package/LumenPDF.exe" -Algorithm SHA256).Hash}
$report | ConvertTo-Json | Set-Content -LiteralPath "$root/dist/package-report.json" -Encoding utf8
$report | ConvertTo-Json
# 便携 zip
$zip=Join-Path $root "dist/LumenPDF-$Version-portable-x64.zip"
if(Test-Path -LiteralPath $zip){Remove-Item -LiteralPath $zip -Force}
Compress-Archive -Path "$package/*" -DestinationPath $zip
"PORTABLE $zip $((Get-Item -LiteralPath $zip).Length)"
# 自写安装程序（installer/，液态玻璃界面，按当前用户安装、无需管理员）：
# 构建引导程序 LumenPDFSetup.exe 与打包器 lpdf_pack.exe（静态 CRT，独立构建树 build/setup），再把便携目录打进去。
if($NoInstaller){exit 0}
cmd /c "`"$root\installer\build_setup.bat`""
if($LASTEXITCODE){throw "安装程序构建失败：$LASTEXITCODE"}
$setup=Join-Path $root "dist/LumenPDF-$Version-setup.exe"
& (Join-Path $root 'build/setup/lpdf_pack.exe') --stub (Join-Path $root 'build/setup/LumenPDFSetup.exe') --source $package --version $Version --out $setup
if($LASTEXITCODE){throw "打包安装程序失败：$LASTEXITCODE"}
"SETUP $setup $((Get-Item -LiteralPath $setup).Length)"
