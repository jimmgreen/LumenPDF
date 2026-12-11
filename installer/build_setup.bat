@echo off
rem 构建自写安装程序（引导程序 LumenPDFSetup.exe、打包器 lpdf_pack.exe、自测 setup_tests.exe）。
rem 独立的构建树 build\setup：整棵树静态链接 CRT（安装程序要在没装 VC++ 运行库的机器上运行）。
setlocal
set "VSLANG=1033"
set "ROOT=%~dp0.."
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (
    echo Visual Studio C++ tools not found.
    exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cmake -S "%ROOT%\installer" -B "%ROOT%\build\setup" -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build "%ROOT%\build\setup" || exit /b 1
ctest --test-dir "%ROOT%\build\setup" --output-on-failure || exit /b 1
