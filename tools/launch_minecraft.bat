@echo off
rem Starts the GTASaCraft Minecraft client (dev launcher, offline name "Dovahkiin").
rem It waits on the title screen until the game (GTA with GtaCraft.asi) is running,
rem then hides its window, loads the mirror world by itself and quits when the game closes.
cd /d "%~dp0..\fabric"
call gradlew.bat runClient --no-configuration-cache -PquitWithGame
