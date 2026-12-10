@echo off
rem The mod tools (MODDING.md in the port's repository) with the Kit's own Python, for example:
rem   modtools extract textures-all
rem upscale needs Pillow and NumPy, which the Kit's Python cannot take: set MODTOOLS_PYTHON to a python.exe of
rem your own that has them (python -m pip install pillow numpy), and this uses that one instead.
setlocal
set "PY=%MODTOOLS_PYTHON%"
if not defined PY set "PY=%~dp0kit\python\python.exe"
"%PY%" "%~dp0kit\scripts\modtools.py" %*
exit /b %ERRORLEVEL%
