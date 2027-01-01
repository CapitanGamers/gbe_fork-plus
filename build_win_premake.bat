@echo off
setlocal EnableDelayedExpansion
cd /d "%~dp0"

set /a "BUILD_DEPS=0"
set /a "GEN_PROJECT=1"
set /a "BUILD_JOBS=-1"
set "BUILD_ARM64=0"

:args_loop
  if "%~1" equ "" (
    goto :args_loop_end
  ) else if "%~1" equ "--deps" (
    set /a "BUILD_DEPS=1"
  ) else if "%~1" equ "--nogen" (
    set /a "GEN_PROJECT=0"
  ) else if "%~1" equ "--arm64" (
    set "BUILD_ARM64=1"
  ) else if "%~1" equ "--j" (
    set /a "BUILD_JOBS=%~2"
    shift /1
  ) else if "%~1" equ "--help" (
    goto :help_page
  ) else (
    1>&2 echo:invalid arg %~1
    goto :end_script_with_err
  )

  shift /1
  goto :args_loop

:args_loop_end
  set /a "MAX_THREADS=2"
  if defined NUMBER_OF_PROCESSORS (
    :: use 70%
    set /a "MAX_THREADS=%NUMBER_OF_PROCESSORS% * 70 / 100"
    if %MAX_THREADS% lss 1 (
      set /a "MAX_THREADS=1"
    )
  )
  if %BUILD_JOBS% geq 1 (
    set /a MAX_THREADS=BUILD_JOBS
  )

  :: check premake
  set "PREMAKE_EXE=third-party\common\win\premake\premake5.exe"
  if not exist "%PREMAKE_EXE%" (
    1>&2 echo:premake wasn't found
    goto :end_script_with_err
  )

  :: build deps
  if %BUILD_DEPS% equ 1 (
    set "CMAKE_GENERATOR=Visual Studio 18 2026"
    set "ARM_DEP="
    if "%BUILD_ARM64%" equ "1" set "ARM_DEP=--arm-build"
    call "%PREMAKE_EXE%" --file="premake5-deps.lua" --64-build --32-build !ARM_DEP! --all-ext --all-build --j=2 --verbose --clean --os=windows vs2026 || (
      goto :end_script_with_err
    )
    goto :end_script
  )

  :: Rebuild cached overlay libraries once when upgrading from an older build.
  if not exist "build\deps\win\vs2026\" (
    1>&2 echo:third-party dependencies were not found; run "build_win_premake.bat --deps" first
    goto :end_script_with_err
  )
  set "OVERLAY_BUILD="
  set "OVERLAY_DIR=build\deps\win\vs2026\ingame_overlay"
  if not exist "!OVERLAY_DIR!\install64\steamem-dx11-lifetime-v2.txt" set "OVERLAY_BUILD=!OVERLAY_BUILD! --64-build"
  if not exist "!OVERLAY_DIR!\install32\steamem-dx11-lifetime-v2.txt" set "OVERLAY_BUILD=!OVERLAY_BUILD! --32-build"
  if "%BUILD_ARM64%" equ "1" if not exist "!OVERLAY_DIR!\installarm\steamem-dx11-lifetime-v2.txt" set "OVERLAY_BUILD=!OVERLAY_BUILD! --arm-build"
  if defined OVERLAY_BUILD (
    set "OVERLAY_EXT="
    if not exist "!OVERLAY_DIR!\src\Windows\DX11Hook.cpp" set "OVERLAY_EXT=--ext-ingame_overlay"
    set "CMAKE_GENERATOR=Visual Studio 18 2026"
    call "%PREMAKE_EXE%" --file="premake5-deps.lua" !OVERLAY_BUILD! !OVERLAY_EXT! --build-ingame_overlay --clean --j=!MAX_THREADS! --os=windows vs2026 || (
      goto :end_script_with_err
    )
  )

  :: check vswhere
  set "VSWHERE_EXE=third-party\common\win\vswhere\vswhere.exe"
  if not exist "%VSWHERE_EXE%" (
    1>&2 echo:vswhere wasn't found
    goto :end_script_with_err
  )

  :: check msbuild
  set "MSBUILD_EXE="
  for /f "tokens=* delims=" %%A in ('"%VSWHERE_EXE%" -prerelease -latest -nocolor -nologo -property installationPath 2^>nul') do (
    set "MSBUILD_EXE=%%~A\MSBuild\Current\Bin\MSBuild.exe"
  )
  :: in case we are running inside a vcvars cmd from a portable buildtools installation without Visual Studio
  if not exist "%MSBUILD_EXE%" (
    for /f "tokens=* delims=" %%A in ('where MSBuild 2^>nul') do (
      set "MSBUILD_EXE=%%~A"
      goto :end_find_custom_msbuild
    )
  )
:end_find_custom_msbuild
  if not exist "%MSBUILD_EXE%" (
    1>&2 echo:MSBuild wasn't found
    goto :end_script_with_err
  )

  :: create .sln
  if %GEN_PROJECT% equ 0 (
    goto :gen_project_end
  )
  call "%PREMAKE_EXE%" --file="premake5.lua" --genproto --dosstub --winrsrc --winsign --os=windows vs2026 || (
    goto :end_script_with_err
  )
:gen_project_end

  :: check .sln
  set "SLN_FILE=build\project\vs2026\win\AnyEm.slnx"
  if not exist "%SLN_FILE%" (
    1>&2 echo:.sln file wasn't found
    goto :end_script_with_err
  )

  :: build .sln
  set "BUILD_TYPES=release debug"
  set "BUILD_PLATFORMS=x64 Win32"
  if "%BUILD_ARM64%" equ "1" set "BUILD_PLATFORMS=x64 Win32 ARM64"
  set "BUILD_TARGETS=tool_file_dos_stub_changer api_regular api_experimental steamem_launcher epic_lan_launcher eos_sdk_emu xbox_gdk_runtime steamclient_experimental_stub steamclient_experimental steamclient_experimental_loader steamclient_experimental_extra lib_game_overlay_renderer tool_lobby_connect tool_generate_interfaces"

  for %%A in (%BUILD_TYPES%) do (
    set "BUILD_TYPE=%%A"
    for %%B in (%BUILD_PLATFORMS%) do (
      set "BUILD_PLATFORM=%%B"
      for %%C in (%BUILD_TARGETS%) do (
        set "BUILD_TARGET=%%C"
        echo. & echo:building !BUILD_TARGET! !BUILD_TYPE! !BUILD_PLATFORM!
        call "%MSBUILD_EXE%" /nologo -m:1 -p:CL_MPCount=%MAX_THREADS% -v:n /p:Configuration=!BUILD_TYPE!,Platform=!BUILD_PLATFORM! /target:!BUILD_TARGET! "%SLN_FILE%" || (
          goto :end_script_with_err
        )
      )
      if /i "!BUILD_PLATFORM!" equ "x64" (
        echo. & echo:building pros_sdk_emu !BUILD_TYPE! x64
        call "%MSBUILD_EXE%" /nologo -m:1 -p:CL_MPCount=%MAX_THREADS% -v:n /p:Configuration=!BUILD_TYPE!,Platform=x64 /target:pros_sdk_emu "%SLN_FILE%" || (
          goto :end_script_with_err
        )
      )
    )
  )

  echo. & echo:packaging ready-to-use AnyEm Steam + Epic release bundle
  powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0package_bundle_win.ps1" -ReleaseDir "build\win\vs2026\release" -OutputZip "build\AnyEm_Release.zip" || (
    goto :end_script_with_err
  )

  goto :end_script

:end_script
  endlocal
  exit /b 0

:end_script_with_err
  endlocal
  exit /b 1

:: show help page
:help_page
  echo:"%~nx0" [switches]
  echo:switches:
  echo:  --deps: rebuild third-party dependencies
  echo:  --nogen: don't regenerate build files
  echo:  --arm64: also build for ARM64 with the ARM64 compiler and dependencies
  echo:  --j: parallel build jobs
  echo:  --help: show this page
  goto :end_script
