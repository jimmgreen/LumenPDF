@echo off
setlocal
cd /d "%~dp0.."
if not exist build\app\liquidglass\lg_runtime.lib exit /b 2
if not exist build\shadow-check mkdir build\shadow-check
cl /nologo /EHsc /O2 /std:c++20 /MD /utf-8 /DNOMINMAX /DUNICODE /D_UNICODE /Ithird_party\LiquidGlassUI\include /Ithird_party\LiquidGlassUI\src /Fobuild\shadow-check\pixels.obj /Febuild\shadow-check\pixels.exe tests\shadow_pixels.cpp /link build\app\liquidglass\liquidglass.lib build\app\liquidglass\lg_runtime.lib d3d11.lib dxgi.lib dcomp.lib dwmapi.lib user32.lib imm32.lib uiautomationcore.lib d2d1.lib dxguid.lib windowscodecs.lib ole32.lib oleaut32.lib shlwapi.lib shell32.lib comdlg32.lib dwrite.lib uuid.lib gdiplus.lib gdi32.lib advapi32.lib comctl32.lib || exit /b 1
build\shadow-check\pixels.exe
exit /b %errorlevel%
