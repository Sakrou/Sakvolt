@echo off
rem Compilation avec Visual Studio (lancer depuis "x64 Native Tools Command Prompt").
rem Sakvolt.exe est cree a la racine du projet ; bin\ ne sert qu'aux fichiers temporaires.
cd /d "%~dp0"
if not exist bin mkdir bin
rc /nologo /fo bin\app.res res\app.rc || exit /b 1
cl /nologo /std:c++17 /O1 /GS- /GR- /EHs-c- /W3 /DUNICODE /D_UNICODE src\main.cpp bin\app.res ^
   /Fobin\ /FeSakvolt.exe ^
   /link /SUBSYSTEM:WINDOWS /MANIFEST:NO /OPT:REF /OPT:ICF ^
   user32.lib gdi32.lib setupapi.lib hid.lib cfgmgr32.lib advapi32.lib comctl32.lib uxtheme.lib || exit /b 1
del bin\app.res bin\main.obj 2>nul
rmdir bin 2>nul
echo OK : Sakvolt.exe
