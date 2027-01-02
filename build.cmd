@echo off
rem Builds build\Fireplace.exe and build\Fireplace.scr (the same binary).
rem Needs Visual Studio 2019/2022 with the "Desktop development with C++"
rem workload; vswhere finds it, so no path is hard-coded.
setlocal

set "ROOT=%~dp0"
set "OUT=%ROOT%build"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"

if not exist "%VSWHERE%" (
    echo vswhere.exe not found - is Visual Studio installed?
    exit /b 1
)
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
    echo Visual Studio with the C++ x64 tools not found.
    exit /b 1
)
rem vcvars64 prints harmless noise on stderr; a broken setup shows up as fxc/cl not found below.
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1

if not exist "%OUT%" mkdir "%OUT%"

echo Compiling shaders...
call :shader vs_5_0 vs_fullscreen post.hlsl || exit /b 1
call :shader ps_5_0 ps_downsample post.hlsl || exit /b 1
call :shader ps_5_0 ps_upsample post.hlsl || exit /b 1
call :shader ps_5_0 ps_composite post.hlsl || exit /b 1
call :shader ps_5_0 ps_fxaa post.hlsl || exit /b 1
call :shader ps_5_0 ps_scene scene.hlsl || exit /b 1
call :shader vs_5_0 vs_char character.hlsl || exit /b 1
call :shader ps_5_0 ps_char character.hlsl || exit /b 1
call :shader vs_5_0 vs_avatar avatar.hlsl || exit /b 1
call :shader ps_5_0 ps_avatar avatar.hlsl || exit /b 1
call :shader vs_5_0 vs_prop prop.hlsl || exit /b 1
call :shader ps_5_0 ps_prop prop.hlsl || exit /b 1
call :shader ps_5_0 ps_prop_depth prop.hlsl || exit /b 1
call :shader vs_5_0 vs_particle particles.hlsl || exit /b 1
call :shader ps_5_0 ps_particle particles.hlsl || exit /b 1
for %%e in (cs_advect cs_advect_back cs_forces cs_curl cs_vorticity cs_divergence cs_jacobi cs_project cs_lights_fine cs_lights_wide) do (
    call :shader cs_5_0 %%e fluid.hlsl || exit /b 1
)
call :shader cs_5_0 cs_sky_lut sky.hlsl || exit /b 1
call :shader cs_5_0 cs_sky_aux sky.hlsl || exit /b 1

echo Compiling resources...
rc /nologo /i "%ROOT%res" /i "%ROOT%assets" /fo "%OUT%\fireplace.res" "%ROOT%res\fireplace.rc" || exit /b 1

echo Compiling program...
cl /nologo /O2 /MT /W4 /EHsc /std:c++17 /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX ^
    /I"%OUT%" /I"%ROOT%res" /I"%ROOT%src" /Fo"%OUT%\\" /Fe"%OUT%\Fireplace.exe" ^
    "%ROOT%src\main.cpp" "%ROOT%src\renderer.cpp" "%ROOT%src\world.cpp" "%ROOT%src\character.cpp" "%ROOT%src\dog.cpp" ^
    "%ROOT%src\settings.cpp" "%ROOT%src\avatar.cpp" "%ROOT%src\render_avatar.cpp" ^
    "%ROOT%src\render_room.cpp" "%ROOT%src\render_props.cpp" "%ROOT%src\pak.cpp" ^
    "%OUT%\fireplace.res" ^
    /link /SUBSYSTEM:WINDOWS /MANIFEST:NO ^
    d3d11.lib dxgi.lib user32.lib gdi32.lib advapi32.lib ole32.lib shell32.lib comctl32.lib windowscodecs.lib || exit /b 1

copy /y "%OUT%\Fireplace.exe" "%OUT%\Fireplace.scr" >nul || exit /b 1
echo Built "%OUT%\Fireplace.scr" and "%OUT%\Fireplace.exe"
endlocal
exit /b 0

:shader
fxc /nologo /O3 /T %1 /E %2 /Vn g_%2 /I "%ROOT%src" /Fh "%OUT%\%2.h" "%ROOT%shaders\%3" >"%OUT%\%2.log" 2>&1
if errorlevel 1 (
    type "%OUT%\%2.log"
    exit /b 1
)
exit /b 0
