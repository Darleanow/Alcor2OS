-- Userland: the compiler options are in clang.cfg.

set_default(false)
add_cxflags("--config=$(projectdir)/user/clang.cfg")
add_ldflags("--config=$(projectdir)/user/clang.cfg")
add_includedirs("include", "../include")

includes("libs.lua", "programs.lua")
