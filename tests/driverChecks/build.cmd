@rem Run from an x64 developer command prompt; needs a Debug x64 build of Irrlicht. Copies its DLLs beside the exe.
cd /d %~dp0
set ROOT=%~dp0..\..
cl /nologo /EHsc /MDd /Zi /MP /std:c++latest /DWIN32 /DWIN64 /D_DEBUG /Fe:driverChecks.exe /I%ROOT%\include /I%ROOT%\source\Irrlicht crash.cpp main.cpp /link /LIBPATH:%ROOT%\lib\Win64-visualStudio Irrlicht.lib user32.lib
copy /y %ROOT%\source\Irrlicht\x64\Debug\*.dll . >nul
