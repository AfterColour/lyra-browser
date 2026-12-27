@echo off
rem Builds and runs the tests of src\sync that need no window: tests\sync\run.bat [merge|crypto|core]
rem (tests\sync\run.bat crypto --write makes vectors.txt anew, which Lyra for Android reads too).
setlocal
set PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer
where cl >nul 2>nul || for /f "usebackq delims=" %%i in (`vswhere -latest -products * -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul
set src=%~dp0..\..\src
set out=%~dp0..\..\build\tests
if "%1"=="" (
  call :one merge || exit /b 1
  call :one crypto || exit /b 1
  call :one core || exit /b 1
) else call :one %1 %2
exit /b %errorlevel%

:one
if not exist "%out%\%1" mkdir "%out%\%1"
set files="%src%\sync\SyncMerge.cpp" "%src%\core\Json.cpp"
if %1==crypto set files="%src%\sync\SyncCrypto.cpp"
if %1==core set files=%files% "%src%\sync\SyncCrypto.cpp" "%src%\sync\SyncCore.cpp" "%src%\sync\SyncHistory.cpp" "%src%\sync\SyncPasswords.cpp" "%src%\sync\WebDavXml.cpp"
cl /nologo /MP /std:c++20 /EHsc /utf-8 /O2 /W3 /DNOMINMAX /I"%src%" "%~dp0%1_test.cpp" %files% /Fo"%out%\%1\\" /Fe"%out%\%1_test.exe" || exit /b 1
set args=
if %1==crypto set args=%2 "%~dp0vectors.txt"
"%out%\%1_test.exe" %args%
exit /b %errorlevel%
