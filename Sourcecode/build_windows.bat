@echo off
gcc -O2 -s -mwindows notepad_win.c -o notepad.exe -static -lcomdlg32 -lshell32 -lole32 -luuid -lgdi32
if errorlevel 1 (echo Build failed) else (echo Built notepad.exe)
pause
