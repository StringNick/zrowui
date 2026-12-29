@echo off
rem t.cmd COMMAND...: runs `blood` in the copy of the source beside this file. It installs nothing, and all it keeps is in this folder:
rem blood\ (the zip of a release), zig\, git\ (MinGit, for `blood pkg fetch`), src\, cache\ and cc.exe from cc.c
set TC=%~dp0
set LOCALAPPDATA=%TC%cache
set XDG_CACHE_HOME=%TC%cache
set BLOOD_CACHE_DIR=%TC%cache\blood
set ZIG_GLOBAL_CACHE_DIR=%TC%cache\zig
set ZIG=%TC%zig\zig.exe
set BLOOD_CC=%TC%cc.exe
set BLOOD_GIT=%TC%git\cmd\git.exe
set BLOOD_PKG_ALLOW_LOCAL=1
set BLOOD_TEST_TIMEOUT_MS=60000
set PATH=%TC%blood\bin;%TC%git\cmd;%PATH%
cd /d %TC%src
%*
