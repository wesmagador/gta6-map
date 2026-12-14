@echo off
setlocal
cd /d "%~dp0"

set "ZIG=D:\Programas\Zip\zig.exe"
set "ZIG_GLOBAL_CACHE_DIR=%~dp0build\zig-global"
set "ZIG_LOCAL_CACHE_DIR=%~dp0build\zig-local"

if not exist build mkdir build
if not exist dist mkdir dist

set "BUILD_WARN=0"

echo [1/4] Gerando sdk\libViceHook.a...
"%ZIG%" dlltool -m i386:x86-64 -d sdk\ViceHook.def -l sdk\libViceHook.a -D ViceHook.dll
if errorlevel 1 exit /b 1

echo [2/4] Compilando dist\ViceMap.asi...
"%ZIG%" c++ -target x86_64-windows-gnu -std=c++17 -O2 -shared -DWIN32_LEAN_AND_MEAN -DNOMINMAX -Wall -Wextra -Wno-nullability-completeness src\vice_map.cpp src\map_overlay.cpp sdk\libViceHook.a -o build\ViceMap.asi -lgdiplus -lgdi32 -luser32 -lxinput1_4 -lmsimg32
if errorlevel 1 exit /b 1

copy /Y "build\ViceMap.asi" "dist\ViceMap.asi" >nul
if errorlevel 1 (
    echo [AVISO] Nao foi possivel copiar build\ViceMap.asi para dist\ViceMap.asi
    set "BUILD_WARN=1"
)

echo [3/4] Compilando e executando testes (build\test_vicemap.exe)...
"%ZIG%" c++ -target x86_64-windows-gnu -std=c++17 -O2 -Wall -Wextra tests\test_vicemap.cpp -o build\test_vicemap.exe
if errorlevel 1 exit /b 1
build\test_vicemap.exe
if errorlevel 1 exit /b 1

echo [4/4] Verificando deploy em %LOCALAPPDATA%\larp\mods...
if exist "%LOCALAPPDATA%\larp\mods" (
    copy /Y "dist\ViceMap.asi" "%LOCALAPPDATA%\larp\mods\ViceMap.asi" >nul
    if errorlevel 1 (
        echo [AVISO] ViceMap.asi em uso pelo jogo - feche o jogo para atualizar.
        set "BUILD_WARN=1"
    ) else (
        echo [OK] Copiado para %LOCALAPPDATA%\larp\mods\ViceMap.asi
    )

    if exist "dist\ViceMapData.bin" (
        copy /Y "dist\ViceMapData.bin" "%LOCALAPPDATA%\larp\mods\ViceMapData.bin" >nul
        echo [OK] Copiado ViceMapData.bin para %LOCALAPPDATA%\larp\mods\ViceMapData.bin
    )

    if not exist "%LOCALAPPDATA%\larp\mods\ViceMap.ini" (
        copy /Y "dist\ViceMap.ini" "%LOCALAPPDATA%\larp\mods\ViceMap.ini" >nul
        echo [OK] Criado %LOCALAPPDATA%\larp\mods\ViceMap.ini
    )
)

echo Build concluido (BUILD_WARN=%BUILD_WARN%)!
exit /b 0
