@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
cl /nologo /W3 /O2 /I "J:\psp-recomp\references\sp00nznet-psprecomp\include" /I "J:\psp-recomp\loopproof\gen" main.c "J:\psp-recomp\loopproof\gen\rt_funcs.c" /Fe:"J:\psp-recomp\loopproof\loopproof.exe" /link /OUT:"J:\psp-recomp\loopproof\loopproof.exe" "J:\psp-recomp\references\sp00nznet-psprecomp\build\Release\psprecomp.lib"
endlocal
