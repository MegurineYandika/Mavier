@echo off
setlocal
g++ -std=c++20 -O3 -DNDEBUG -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type ^
  src\main.cpp src\config.cpp src\beatmap.cpp src\replay.cpp ^
  src\simulation.cpp src\difficulty.cpp src\osuapi.cpp src\dual_ending.cpp src\audio.cpp src\skin.cpp ^
  src\cuda_nv12.cpp src\renderer.cpp src\taiko_mode.cpp src\catch_mode.cpp ^
  -o mercuryc-engine.exe ^
  -lopengl32 -lgdi32 -lgdiplus -lole32 -luser32 -lwinhttp
if errorlevel 1 exit /b 1
echo Built mercuryc-engine.exe successfully.
