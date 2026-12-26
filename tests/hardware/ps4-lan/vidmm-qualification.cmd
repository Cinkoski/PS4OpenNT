@echo off
rem SPDX-License-Identifier: GPL-3.0-or-later
setlocal EnableExtensions DisableDelayedExpansion
set "failed=0"
set "d3dfeat=%~dp0d3dfeat.exe"
set "probe_log=%TEMP%\vidmm-qualification-%RANDOM%-%RANDOM%.log"
if not "%~2"=="" (
    if /i not "%~2"=="owned" goto invalid_profile
    if /i not "%~1"=="full" goto invalid_profile
    if not "%D3DFEAT_PS4_VRAM_MIB%"=="32" goto invalid_profile
    if not "%~3"=="" goto invalid_profile
)
if /i "%~1"=="smoke" goto smoke
if not "%~1"=="" if /i not "%~1"=="full" goto invalid_profile
if exist "%probe_log%" (
    echo VIDMM_QUALIFICATION failed=1 reason=log_exists
    exit /b 1
)
set "D3DFEAT_PS4_VRAM_COLOR="
set "D3DFEAT_PS4_VRAM_PRESSURE="
set "D3DFEAT_PS4_VRAM="
set "D3DFEAT_PS4_RAM=1"
call :check_probe ram_evict "D3DFEAT_RAM_EVICT step=compare nt=0x00000000 result=pass"
set "D3DFEAT_PS4_RAM="
set "D3DFEAT_PS4_VRAM=1"
call :check_probe vram_evict "D3DFEAT_VRAM_EVICT step=compare nt=0x00000000 result=pass"
set "D3DFEAT_PS4_VRAM="
if /i "%~2"=="owned" (
    set "D3DFEAT_PS4_VRAM_PRESSURE=owned"
    call :check_probe local_reclaim_owned "D3DFEAT_VRAM_PRESSURE step=compare nt=0x00000000 result=pass" "D3DFEAT_VRAM_PRESSURE owned_victim_verified=1"
) else (
    set "D3DFEAT_PS4_VRAM_PRESSURE=reclaim"
    call :check_probe local_reclaim "D3DFEAT_VRAM_PRESSURE step=compare nt=0x00000000 result=pass" " placement=local_reclaim"
)
set "D3DFEAT_PS4_VRAM_PRESSURE=ram"
call :check_probe ram_fallback "D3DFEAT_VRAM_PRESSURE step=compare nt=0x00000000 result=pass" " placement=ram_fallback"
set "D3DFEAT_PS4_VRAM_PRESSURE=discard"
call :check_probe pressure_discard "D3DFEAT_VRAM_PRESSURE step=compare nt=0x00000000 result=pass" "D3DFEAT_VRAM_PRESSURE offered_evicted=1 discarded=1 contents_reinitialized=1"
del "%probe_log%"
for %%T in (vsync gpustats damageprobe glprimaryprobe blurprobe overlapprobe) do (
    call :stamp %%T start
    "C:\PS4-Tests\wddmuitest.exe" --%%T || set "failed=1"
    call :stamp %%T end
)
echo VIDMM_QUALIFICATION failed=%failed%
exit /b %failed%

:invalid_profile
echo VIDMM_QUALIFICATION failed=1 reason=invalid_profile
exit /b 1

:smoke
call :stamp vsync start
"C:\PS4-Tests\wddmuitest.exe" --vsync || set "failed=1"
call :stamp vsync end
echo VIDMM_QUALIFICATION failed=%failed%
exit /b %failed%

:check_probe
call :stamp %~1 start
"%d3dfeat%" > "%probe_log%" 2>&1
set "probe_status=%ERRORLEVEL%"
call :stamp %~1 end
type "%probe_log%"
if not "%probe_status%"=="0" goto probe_failed
findstr /l /c:"%~2" "%probe_log%" >nul || goto probe_failed
if not "%~3"=="" (
    findstr /l /c:"%~3" "%probe_log%" >nul || goto probe_failed
)
echo VIDMM_PROBE name=%~1 result=pass
exit /b 0

:probe_failed
set "failed=1"
echo VIDMM_PROBE name=%~1 result=fail exit=%probe_status%
exit /b 1

:stamp
echo VIDMM_TIMER name=%~1 event=%~2 local_time=%TIME%
exit /b 0
